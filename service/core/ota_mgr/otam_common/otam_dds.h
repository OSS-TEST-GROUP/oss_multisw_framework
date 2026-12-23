#ifndef DDS_ABSTRACTION_H_
#define DDS_ABSTRACTION_H_

#include <string>
#include <memory>
#include <cstdint> // For uint32_t

/**
 * @file otam_dds.h
 * @brief Defines the abstract DdsAbstraction class for DDS communication.
 */

/**
 * @brief Abstract base class for DDS communication functionalities.
 * This class provides a common interface for creating DDS instances,
 * setting QoS, writing, and reading DDS messages.
 */
class OtamDds {
 public:
  /**
   * @brief Virtual destructor for DdsAbstraction.
   * Ensures proper cleanup of derived DDS implementation classes.
   */
  // LCOV_EXCL_START — 도달 불가: 추상 클래스의 deleting destructor(D0).
  // 컴파일러는 이 선언 한 줄에서 함수를 둘 만든다 — 정리만 하는 D2 와,
  // 정리 후 메모리까지 반납하는 D0(vtable 에 실리는 쪽)다. D0 는 delete 대상의
  // **실제 타입이 정확히 OtamDds 일 때만** 호출되는데, OtamDds 는 순수 가상 함수
  // 5개를 가진 추상 클래스라 그런 객체가 존재할 수 없다. 파생 클래스를 기반
  // 포인터로 delete 해도 호출되는 것은 파생 클래스의 D0 이고, OtamDds 쪽은
  // D2 만 탄다(실측: D2 864회 / D0 0회).
  // 따라서 어떤 테스트로도 커버할 수 없어 이 파일의 펑션 커버리지가 50% 에
  // 묶인다. 측정에서 제외한다 — 도달 불가 코드이지 미검증 코드가 아니다.
  virtual ~OtamDds() = default;
  // LCOV_EXCL_STOP

  /**
   * @brief Creates necessary DDS communication instances for a given topic.
   * This includes Participant, Subscriber, and Publisher. [cite: 39]
   * @param topic The DDS topic string to create instances for. [cite: 39]
   * @exception DDS Exception
   * @cycle Once [cite: 39]
   */
  virtual void Create(const std::string& topic, std::shared_ptr<void> type, std::shared_ptr<void> listener, bool transient_local = false) = 0;

  /**
   * @brief Changes the QoS (Quality of Service) settings from default to specified. [cite: 40]
   * @param qos The uint32 value representing the desired QoS settings. [cite: 40]
   * @exception DDS Exception
   * @cycle Once [cite: 40]
   */
  virtual void SetQos(uint32_t qos) = 0;

  /**
   * @brief Sends a DDS message. [cite: 41]
   * The message is passed as a shared pointer to void, requiring dynamic_cast
   * in the derived class to the actual message type.
   * @param message A shared pointer to the DDS message to be sent. [cite: 41]
   * @exception DDS Exception [cite: 41]
   * @cycle On Demand [cite: 41]
   */
  virtual void Write(std::shared_ptr<void> message) = 0;

  /**
   * @brief Receives a DDS message. [cite: 42]
   * The received message data is populated into the provided shared pointer.
   * @param message A shared pointer to void where the received DDS message data will be stored. [cite: 42]
   * @exception DDS Exception [cite: 42]
   * @cycle Event Driven [cite: 42]
   */
  virtual void Read(std::shared_ptr<void> message) = 0; // Or potentially a callback mechanism for event-driven reads

  /**
   * @brief Explicitly destroys all DDS entities
   * This method should be called before the object is destroyed to ensure
   * proper cleanup of DDS resources in a controlled manner.
   * @cycle Once (typically called in Stop() method)
   */
  virtual void Destroy() = 0;
};

#endif  // DDS_ABSTRACTION_H_