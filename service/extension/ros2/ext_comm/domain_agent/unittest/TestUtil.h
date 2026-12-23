// domain_agent 단위 테스트 공용 도구 — 임시 디렉터리, 환경변수 복원, 가짜 docker.
//
// 왜 가짜 docker 인가: domain_agent 는 마운트가 없는 배포에서 `docker run` 헬퍼로
// 호스트 파일을 읽고 쓴다(popen). 유닛 레인 컨테이너에는 docker CLI 가 없고, 있더라도
// 실제 컨테이너를 띄우는 것은 유닛 테스트의 몫이 아니다. PATH 맨 앞에 셸 스크립트를
// 두면 popen 이 그것을 부르므로, 넘긴 인자·stdin 과 종료 코드를 결정적으로 다룰 수 있다.
#pragma once

#include <unistd.h>

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <optional>
#include <sstream>
#include <string>

namespace domain_agent_test {

/** 테스트마다 새로 만들고 소멸 시 통째로 지우는 임시 디렉터리. */
class TempDir {
  public:
    TempDir() {
        std::string tmpl = (std::filesystem::temp_directory_path() / "domain_agent_ut.XXXXXX").string();
        path_ = ::mkdtemp(tmpl.data());
    }
    ~TempDir() {
        std::error_code ec;
        std::filesystem::remove_all(path_, ec);
    }
    TempDir(const TempDir&) = delete;
    TempDir& operator=(const TempDir&) = delete;

    /** 디렉터리 안의 [name] 절대경로. */
    std::string File(const std::string& name) const { return path_ + "/" + name; }
    const std::string& path() const { return path_; }

  private:
    std::string path_;
};

/** 환경변수 하나를 바꾸고 소멸 시 원래 값(또는 미설정)으로 되돌린다. */
class EnvGuard {
  public:
    /** [value] 가 nullopt 면 unset 한다. */
    EnvGuard(const char* name, std::optional<std::string> value) : name_(name) {
        if (const char* old = std::getenv(name)) old_ = old;
        if (value) {
            ::setenv(name, value->c_str(), 1);
        } else {
            ::unsetenv(name);
        }
    }
    ~EnvGuard() {
        if (old_) {
            ::setenv(name_.c_str(), old_->c_str(), 1);
        } else {
            ::unsetenv(name_.c_str());
        }
    }
    EnvGuard(const EnvGuard&) = delete;
    EnvGuard& operator=(const EnvGuard&) = delete;

  private:
    std::string name_;
    std::optional<std::string> old_;
};

/** 파일 전체를 읽는다. 없으면 빈 문자열. */
inline std::string ReadAll(const std::string& path) {
    std::ifstream in(path);
    std::ostringstream ss;
    ss << in.rdbuf();
    return ss.str();
}

/** [path] 에 [body] 를 그대로 쓴다. */
inline void WriteAll(const std::string& path, const std::string& body) {
    std::ofstream(path, std::ios::trunc) << body;
}

/**
 * PATH 맨 앞에 가짜 `docker` 를 둔다.
 *
 *  - 모든 호출의 인자를 args.log 에 한 줄씩 남긴다.
 *  - `docker inspect`        : image 파일 내용을 출력한다(없으면 아무것도).
 *  - `docker run --rm -i ...`: (쓰기 헬퍼) stdin 을 stdin.txt 로 받는다.
 *  - `docker run --rm ...`   : (읽기 헬퍼) read 파일 내용을 출력한다.
 *  - 종료 코드는 rc 파일 내용(없으면 0).
 */
class FakeDocker {
  public:
    FakeDocker() : path_guard_("PATH", dir_.path() + ":" + CurrentPath()) {
        const std::string script =
            "#!/bin/sh\n"
            "D='" + dir_.path() + "'\n"
            "echo \"$*\" >> \"$D/args.log\"\n"
            "rc=0; [ -f \"$D/rc\" ] && rc=$(cat \"$D/rc\")\n"
            "case \"$1\" in\n"
            "  inspect) [ -f \"$D/image\" ] && cat \"$D/image\" ;;\n"
            "  run) if [ \"$3\" = \"-i\" ]; then cat > \"$D/stdin.txt\"; "
            "else [ -f \"$D/read\" ] && cat \"$D/read\"; fi ;;\n"
            "esac\n"
            "exit $rc\n";
        WriteAll(dir_.File("docker"), script);
        std::filesystem::permissions(dir_.File("docker"), std::filesystem::perms::owner_all);
    }

    /** `docker inspect` 가 돌려줄 이미지 이름. */
    void SetImage(const std::string& image) { WriteAll(dir_.File("image"), image + "\n"); }
    /** 읽기 헬퍼가 출력할 호스트 파일 내용. */
    void SetReadBody(const std::string& body) { WriteAll(dir_.File("read"), body); }
    /** 모든 호출의 종료 코드. */
    void SetExitCode(int rc) { WriteAll(dir_.File("rc"), std::to_string(rc)); }

    std::string Args() const { return ReadAll(dir_.File("args.log")); }
    std::string Stdin() const { return ReadAll(dir_.File("stdin.txt")); }

  private:
    static std::string CurrentPath() {
        const char* p = std::getenv("PATH");
        return p ? p : "/usr/bin:/bin";
    }

    TempDir dir_;
    EnvGuard path_guard_;
};

}  // namespace domain_agent_test
