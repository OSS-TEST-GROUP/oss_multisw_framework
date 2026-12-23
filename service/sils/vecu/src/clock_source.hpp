// IClockSource -- SiLS vECU clock port (architecture v3 Final §8, hexagonal port).
//
// The tick loop drives the vECU through ONE port with two adapters, so the probe
// body is clock-mode-agnostic:
//
//   while (clock->WaitForNextTick(tick)) { <do the tick's work>; clock->TickDone(tick); }
//
//   - WallClockSource   (§8.1 WallClock): free-running, period_ms cadence, no
//                        determinism -- the Phase 1 behavior, preserved exactly.
//   - LockstepClockSource (§8.2 LockstepClock): blocks until a ClockMaster
//                        TickGrant, replies TickComplete after the tick's work.
//
// This is the first port introduced (clock has two real implementations, so the
// abstraction is earned). IBus/IBehavior/IPlant/IScenario follow the same shape
// when a second implementation appears (plant at L3, behavior at L2, ...), not
// speculatively.
//
// LockstepClockSource creates its own tick-control endpoints on the SHARED run
// participant/domain (§12.1). TickControl types come from the generated headers.

#ifndef SILS_VECU_CLOCK_SOURCE_HPP
#define SILS_VECU_CLOCK_SOURCE_HPP

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <iostream>
#include <memory>
#include <mutex>
#include <queue>
#include <string>
#include <thread>

#include <fastdds/dds/domain/DomainParticipant.hpp>
#include <fastdds/dds/publisher/DataWriter.hpp>
#include <fastdds/dds/publisher/Publisher.hpp>
#include <fastdds/dds/publisher/qos/DataWriterQos.hpp>
#include <fastdds/dds/subscriber/DataReader.hpp>
#include <fastdds/dds/subscriber/DataReaderListener.hpp>
#include <fastdds/dds/subscriber/SampleInfo.hpp>
#include <fastdds/dds/subscriber/Subscriber.hpp>
#include <fastdds/dds/subscriber/qos/DataReaderQos.hpp>
#include <fastdds/dds/topic/TypeSupport.hpp>

#include "TickControlPubSubTypes.hpp"

namespace sils {

// Process-wide guard serializing JSONL trace writes to std::cout. A plant-coupling run
// emits trace lines from MULTIPLE threads -- the main tick loop, each DDS staging listener
// (one per in-channel), and this clock's TickDone -- and `std::cout << a << b << std::endl`
// is NOT atomic across threads, so concurrent writers interleave into corrupt (unparseable)
// lines. That surfaces downstream as phantom "froze never-received input" violations when a
// listener's input_received line is shredded by a concurrent write. Every trace emitter that
// can run off the main thread locks this. Function-local static so it is safe to define in a
// header included by several TUs.
inline std::mutex& TraceMutex() {
    static std::mutex m;
    return m;
}

struct TickInfo {
    uint64_t seq = 0;
    int64_t sim_time_ns = 0;
    int64_t dt_ns = 0;
};

// Port.
class IClockSource {
public:
    virtual ~IClockSource() = default;
    // Block until the next tick is available. Returns false when the run should end
    // (stop signal, or clock master finished / went away). Fills `out` on true.
    virtual bool WaitForNextTick(TickInfo& out) = 0;
    // The tick's work is done: lockstep replies TickComplete; wall is a no-op.
    virtual void TickDone(const TickInfo& tick) = 0;
    // Release any DDS/clock resources created on a shared DomainParticipant before
    // the participant itself is destroyed. Safe to call multiple times (idempotent).
    virtual void Shutdown() {}
    virtual const char* mode() const = 0;
};

// --- WallClock adapter (§8.1) -----------------------------------------------
// Preserves Phase 1 behavior: publish immediately, then a period_ms gap between
// ticks, checking the stop flag in small slices. sim_time is a nominal
// period-derived value (wall runs are non-deterministic by construction).
class WallClockSource : public IClockSource {
public:
    WallClockSource(int period_ms, std::atomic<bool>* stop)
        : period_ms_(period_ms), stop_(stop) {}

    bool WaitForNextTick(TickInfo& out) override {
        if (stop_->load()) return false;
        if (seq_ > 0) {  // gap between ticks (not before the first)
            for (int w = 0; w < period_ms_ && !stop_->load(); w += 50) {
                std::this_thread::sleep_for(std::chrono::milliseconds(std::min(50, period_ms_ - w)));
            }
            if (stop_->load()) return false;
        }
        ++seq_;
        out.seq = seq_;
        out.dt_ns = static_cast<int64_t>(period_ms_) * 1000000LL;
        out.sim_time_ns = static_cast<int64_t>(seq_) * out.dt_ns;
        return true;
    }
    void TickDone(const TickInfo&) override {}
    const char* mode() const override { return "wall"; }

private:
    int period_ms_;
    std::atomic<bool>* stop_;
    uint64_t seq_ = 0;
};

// --- Lockstep adapter (§8.2) ------------------------------------------------
class LockstepClockSource : public IClockSource {
public:
    LockstepClockSource(eprosima::fastdds::dds::DomainParticipant* participant,
                        std::string run_id, std::string participant_id,
                        std::atomic<bool>* stop)
        : run_id_(std::move(run_id)),
          participant_id_(std::move(participant_id)),
          stop_(stop),
          participant_(participant),
          listener_(&queue_, &master_gone_) {
        using namespace eprosima::fastdds::dds;

        grant_type_ = TypeSupport(new TickGrantPubSubType());
        grant_type_.register_type(participant_);
        complete_type_ = TypeSupport(new TickCompletePubSubType());
        complete_type_.register_type(participant_);

        subscriber_ = participant_->create_subscriber(SUBSCRIBER_QOS_DEFAULT, nullptr);
        publisher_ = participant_->create_publisher(PUBLISHER_QOS_DEFAULT, nullptr);

        grant_topic_ = participant_->create_topic(
            "sils/tick/grant", grant_type_.get_type_name(), TOPIC_QOS_DEFAULT);
        complete_topic_ = participant_->create_topic(
            "sils/tick/complete", complete_type_.get_type_name(), TOPIC_QOS_DEFAULT);

        // Control plane is RELIABLE + KEEP_LAST(deep) so no grant is silently dropped.
        DataReaderQos rqos = DATAREADER_QOS_DEFAULT;
        rqos.reliability().kind = RELIABLE_RELIABILITY_QOS;
        rqos.history().kind = KEEP_LAST_HISTORY_QOS;
        rqos.history().depth = 256;
        grant_reader_ = subscriber_->create_datareader(grant_topic_, rqos, &listener_);

        DataWriterQos wqos = DATAWRITER_QOS_DEFAULT;
        wqos.reliability().kind = RELIABLE_RELIABILITY_QOS;
        complete_writer_ = publisher_->create_datawriter(complete_topic_, wqos, nullptr);
    }

    bool WaitForNextTick(TickInfo& out) override {
        return queue_.pop(out, stop_, &master_gone_);
    }

    void TickDone(const TickInfo& tick) override {
        TickComplete msg;
        msg.run_id(run_id_);
        msg.tick_seq(tick.seq);
        msg.participant_id(participant_id_);
        msg.status(0);
        if (complete_writer_) {
            complete_writer_->write(&msg);
        }
        // Trace line matches evaluate.py's lockstep contract (§8.2): the adapter
        // owns emission of tick_complete since it knows when the ack is sent. Locked so
        // it can't interleave with a probe/listener trace line on another thread.
        std::lock_guard<std::mutex> lk(TraceMutex());
        std::cout << "{\"run_id\":\"" << run_id_ << "\",\"instance_id\":\""
                  << participant_id_ << "\",\"event\":\"tick_complete\",\"tick_seq\":"
                  << tick.seq << ",\"sim_time_ns\":" << tick.sim_time_ns << "}" << std::endl;
    }

    // Explicit teardown on shared participant before participant deletion.
    // Note: intentionally NOT called from ~LockstepClockSource() so legacy callers
    // that invoke participant->delete_contained_entities() before clock.reset() stay safe.
    void Shutdown() override {
        if (!participant_) return;

        if (grant_reader_) {
            grant_reader_->set_listener(nullptr);
            if (subscriber_) subscriber_->delete_datareader(grant_reader_);
            grant_reader_ = nullptr;
        }
        if (complete_writer_) {
            if (publisher_) publisher_->delete_datawriter(complete_writer_);
            complete_writer_ = nullptr;
        }
        if (grant_topic_) {
            participant_->delete_topic(grant_topic_);
            grant_topic_ = nullptr;
        }
        if (complete_topic_) {
            participant_->delete_topic(complete_topic_);
            complete_topic_ = nullptr;
        }
        if (subscriber_) {
            participant_->delete_subscriber(subscriber_);
            subscriber_ = nullptr;
        }
        if (publisher_) {
            participant_->delete_publisher(publisher_);
            publisher_ = nullptr;
        }
        participant_ = nullptr;
    }

    const char* mode() const override { return "lockstep"; }

private:
    // Thread-safe grant queue; pop() wakes periodically to re-check the stop flag
    // so a stop unblocks the tick loop without needing to signal from a handler.
    class GrantQueue {
    public:
        void push(const TickInfo& t) {
            { std::lock_guard<std::mutex> l(m_); q_.push(t); }
            cv_.notify_one();
        }
        // Wake a blocked pop() without enqueuing (used when the master disconnects).
        void wake() { cv_.notify_all(); }
        bool pop(TickInfo& out, std::atomic<bool>* stop, std::atomic<bool>* master_gone) {
            std::unique_lock<std::mutex> l(m_);
            while (true) {
                if (!q_.empty()) { out = q_.front(); q_.pop(); return true; }
                if (stop->load()) return false;
                if (master_gone->load()) return false;  // ClockMaster finished -> end the run
                cv_.wait_for(l, std::chrono::milliseconds(100));
            }
        }
    private:
        std::mutex m_;
        std::condition_variable cv_;
        std::queue<TickInfo> q_;
    };

    class GrantListener : public eprosima::fastdds::dds::DataReaderListener {
    public:
        GrantListener(GrantQueue* q, std::atomic<bool>* master_gone)
            : q_(q), master_gone_(master_gone) {}
        void on_subscription_matched(
            eprosima::fastdds::dds::DataReader* /*reader*/,
            const eprosima::fastdds::dds::SubscriptionMatchedStatus& info) override {
            if (info.current_count > 0) ever_matched_ = true;
            // The ClockMaster's grant writer went away AFTER we had matched it -> the run's
            // ticks are done. End cleanly (like a stop signal) so a lockstep participant
            // self-terminates when the master finishes, instead of hanging forever on a grant
            // that will never come. `ever_matched_` guards against pre-discovery 0-counts.
            if (ever_matched_ && info.current_count == 0) {
                master_gone_->store(true);
                q_->wake();
            }
        }
        void on_data_available(eprosima::fastdds::dds::DataReader* reader) override {
            TickGrant g;
            eprosima::fastdds::dds::SampleInfo info;
            while (reader->take_next_sample(&g, &info) == eprosima::fastdds::dds::RETCODE_OK) {
                if (info.valid_data) {
                    TickInfo t;
                    t.seq = g.tick_seq();
                    t.sim_time_ns = g.sim_time_ns();
                    t.dt_ns = g.dt_ns();
                    q_->push(t);
                }
            }
        }
    private:
        GrantQueue* q_;
        std::atomic<bool>* master_gone_;
        bool ever_matched_ = false;
    };

    std::string run_id_;
    std::string participant_id_;
    std::atomic<bool>* stop_;
    eprosima::fastdds::dds::DomainParticipant* participant_;
    eprosima::fastdds::dds::TypeSupport grant_type_;
    eprosima::fastdds::dds::TypeSupport complete_type_;
    eprosima::fastdds::dds::Subscriber* subscriber_ = nullptr;
    eprosima::fastdds::dds::Publisher* publisher_ = nullptr;
    eprosima::fastdds::dds::Topic* grant_topic_ = nullptr;
    eprosima::fastdds::dds::Topic* complete_topic_ = nullptr;
    eprosima::fastdds::dds::DataReader* grant_reader_ = nullptr;
    eprosima::fastdds::dds::DataWriter* complete_writer_ = nullptr;
    // Set by the grant listener when the ClockMaster's writer disconnects (run's ticks done).
    // Declared before queue_/listener_ so its address is valid when listener_ captures it.
    std::atomic<bool> master_gone_{false};
    GrantQueue queue_;
    GrantListener listener_;
};

// Factory: SILS_CLOCK_MODE selects the adapter. participant is only needed for
// lockstep (control-plane endpoints); wall ignores it.
inline std::unique_ptr<IClockSource> MakeClockSource(
    const std::string& mode, int period_ms, std::atomic<bool>* stop,
    eprosima::fastdds::dds::DomainParticipant* participant,
    const std::string& run_id, const std::string& participant_id) {
    if (mode == "lockstep") {
        return std::make_unique<LockstepClockSource>(participant, run_id, participant_id, stop);
    }
    return std::make_unique<WallClockSource>(period_ms, stop);
}

}  // namespace sils

#endif  // SILS_VECU_CLOCK_SOURCE_HPP
