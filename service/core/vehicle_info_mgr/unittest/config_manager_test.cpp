#include "gtest/gtest.h"
#include "ConfigManager.h"
#include "VssTree.h"
#include <fstream>
#include <memory>
#include <cstdlib>

class ConfigManagerTest : public ::testing::Test {
protected:
    std::optional<std::string> getEnv(const std::string& key) {
        const char* val = std::getenv(key.c_str());
        return val ? std::optional<std::string>(val) : std::nullopt;
    }
};

TEST_F(ConfigManagerTest, GetInstanceReturnsSameReference) {
    auto& instance1 = ConfigManager::getInstance();
    auto& instance2 = ConfigManager::getInstance();
    EXPECT_EQ(&instance1, &instance2);
}

TEST_F(ConfigManagerTest, InitializeFromNullTree) {
    auto& config = ConfigManager::getInstance();
    // Passing null tree should log warning and return early without crash
    config.initializeFromTree(nullptr);
    SUCCEED();
}

TEST_F(ConfigManagerTest, InitializeFromNonExistentHimTree) {
    auto& config = ConfigManager::getInstance();
    // Invalid him file results in empty/invalid tree
    auto tree = std::make_shared<viss::VSSTree>("/non_existent_file.him");
    config.initializeFromTree(tree);
    SUCCEED();
}

TEST_F(ConfigManagerTest, InitializeFromValidServerTree) {
    auto& config = ConfigManager::getInstance();

    // 이 테스트는 리포지토리가 배포하는 config/forest/server.json 이 제대로
    // 파싱되어 ConfigManager 에 반영되는지를 본다. 아래 단언값들은 그 파일의
    // default 값이 정본이므로, 경로는 실제 설치본을 가리켜야 한다.
    //
    // 경로 해석은 같은 디렉터리의 dds_provider_test.cpp 와 같은 관례를 쓴다 —
    // run_unittest.sh / Jenkinsfile 이 VEHICLE_CONFIG_PATH 를 내보낸다.
    const auto config_env = getEnv("VEHICLE_CONFIG_PATH");
    const std::string config_dir = config_env.value_or("../config");
    const std::string server_json = config_dir + "/forest/server.json";

    {
        std::ifstream probe(server_json);
        if (!probe.good()) {
            // 환경변수가 주어졌는데 파일이 없다면 설치 산출물이 빠진 것이다 — 실패.
            // 환경변수 없이 수동 실행한 경우라면 판단할 근거가 없으므로 건너뛴다.
            if (config_env.has_value()) {
                FAIL() << "VEHICLE_CONFIG_PATH 가 가리키는 곳에 server.json 이 없다: "
                       << server_json;
            }
            GTEST_SKIP() << "server.json 을 찾지 못했다 (" << server_json
                         << "). VEHICLE_CONFIG_PATH 를 설정하고 실행할 것.";
        }
    }

    std::string temp_dir = "/tmp/viss_cfg_valid_test";
    system(("mkdir -p " + temp_dir).c_str());

    std::string him_file = temp_dir + "/test_server.him";
    std::ofstream hf(him_file);
    hf << "HIM:\n"
       << "  type: branch\n"
       << "  description: test\n"
       << "HIM.Server:\n"
       << "  type: direct\n"
       << "  domain: Server.Capabilities.ResourceData\n"
       << "  version: 0.1\n"
       << "  local: " << server_json << "\n"
       << "  description: Server tree\n";
    hf.close();

    auto tree = std::make_shared<viss::VSSTree>(him_file);
    ASSERT_TRUE(tree->isValid());
    config.initializeFromTree(tree);

    // Verify loaded properties from server.json
    EXPECT_FALSE(config.getSupportedProtocols().empty());
    EXPECT_EQ(config.http.port, 7443);
    EXPECT_EQ(config.http.certPath, "security/cert.pem");
    EXPECT_EQ(config.http.keyPath, "security/key.pem");
    EXPECT_EQ(config.mqtt.port, 8883);
    EXPECT_EQ(config.websocket.port, 7444);
    EXPECT_EQ(config.websocket.certPath, "security/cert.pem");
    EXPECT_EQ(config.websocket.keyPath, "security/key.pem");
    EXPECT_EQ(config.grpc.port, 5443);
    EXPECT_EQ(config.dds.domainId, 0u);
    EXPECT_EQ(config.dds.topicPrefix, "viss");
    EXPECT_EQ(config.uds.path, "var/tmp/vissv3/udsMgr.sock");
    EXPECT_FALSE(config.provider.supportedProtocols.empty());
    EXPECT_EQ(config.provider.grpcAddress, "localhost:50051");
    EXPECT_EQ(config.provider.udsPath, "var/tmp/vissv3/provider.sock");

    system(("rm -rf " + temp_dir).c_str());
}

TEST_F(ConfigManagerTest, GetterSetterTests) {
    auto& config = ConfigManager::getInstance();
    config.setHimPath("/test/path/viss.him");
    EXPECT_EQ(config.getHimPath(), "/test/path/viss.him");

    config.setHimDirectory("/test/path");
    EXPECT_EQ(config.getHimDirectory(), "/test/path");

    std::vector<std::string> protos = {"HTTP", "WSS"};
    config.setSupportedProtocols(protos);
    EXPECT_EQ(config.getSupportedProtocols(), protos);
}

TEST_F(ConfigManagerTest, InitializeFromEmptyDefaultValuesTree) {
    // Create a temporary JSON and HIM file with empty default values to test (!node->DefaultValue.empty()) false branch
    std::string temp_dir = "/tmp/viss_cfg_test";
    system(("mkdir -p " + temp_dir + "/forest").c_str());

    std::string json_file = temp_dir + "/forest/server_empty.json";
    std::ofstream jf(json_file);
    jf << R"({
  "Server": {
    "children": {
      "Config": {
        "children": {
          "Protocol": {
            "children": {
              "Http": {
                "children": {
                  "Primary": {
                    "children": {
                      "PortNum": { "datatype": "uint32", "type": "attribute" },
                      "CertPath": { "datatype": "string", "type": "attribute" },
                      "KeyPath": { "datatype": "string", "type": "attribute" }
                    },
                    "type": "branch"
                  }
                },
                "type": "branch"
              },
              "Mqtt": {
                "children": {
                  "PortNum": { "datatype": "uint32", "type": "attribute" },
                  "Primary": {
                    "children": {
                      "Topic": { "datatype": "string", "type": "attribute" }
                    },
                    "type": "branch"
                  }
                },
                "type": "branch"
              },
              "Websocket": {
                "children": {
                  "Primary": {
                    "children": {
                      "PortNum": { "datatype": "uint32", "type": "attribute" },
                      "CertPath": { "datatype": "string", "type": "attribute" },
                      "KeyPath": { "datatype": "string", "type": "attribute" }
                    },
                    "type": "branch"
                  }
                },
                "type": "branch"
              },
              "Grpc": {
                "children": {
                  "Protobuf": {
                    "children": {
                      "PortNum": { "datatype": "uint32", "type": "attribute" }
                    },
                    "type": "branch"
                  }
                },
                "type": "branch"
              },
              "Dds": {
                "children": {
                  "DomainId": { "datatype": "uint32", "type": "attribute" },
                  "TopicPrefix": { "datatype": "string", "type": "attribute" }
                },
                "type": "branch"
              },
              "Uds": {
                "children": {
                  "Path": { "datatype": "string", "type": "attribute" }
                },
                "type": "branch"
              }
            },
            "type": "branch"
          },
          "Provider": {
            "children": {
              "SupportedProtocols": { "datatype": "string[]", "type": "attribute" },
              "Grpc": {
                "children": {
                  "Address": { "datatype": "string", "type": "attribute" }
                },
                "type": "branch"
              },
              "Uds": {
                "children": {
                  "Path": { "datatype": "string", "type": "attribute" }
                },
                "type": "branch"
              }
            },
            "type": "branch"
          }
        },
        "type": "branch"
      },
      "Support": {
        "children": {
          "Protocol": { "datatype": "string[]", "type": "attribute" }
        },
        "type": "branch"
      }
    },
    "type": "branch"
  }
})";
    jf.close();

    std::string him_file = temp_dir + "/test_empty.him";
    std::ofstream hf(him_file);
    hf << "HIM:\n"
       << "  type: branch\n"
       << "  description: test\n"
       << "HIM.Server:\n"
       << "  type: direct\n"
       << "  domain: Server.Capabilities.ResourceData\n"
       << "  version: 0.1\n"
       << "  local: forest/server_empty.json\n"
       << "  description: Server tree\n";
    hf.close();

    auto tree = std::make_shared<viss::VSSTree>(him_file);
    auto& config = ConfigManager::getInstance();
    config.initializeFromTree(tree);

    // Clean up
    system(("rm -rf " + temp_dir).c_str());
    SUCCEED();
}

// 보드별 프로바이더 주소를 설정 파일 대신 env(VISS_PROVIDER_GRPC_ADDRESS)로 덮어쓴다.
TEST_F(ConfigManagerTest, ProviderGrpcAddressEnvOverride) {
    const std::string temp_dir = "/tmp/viss_cfg_env_test";
    system(("mkdir -p " + temp_dir + "/forest").c_str());

    const std::string json_file = temp_dir + "/forest/server_provider.json";
    std::ofstream jf(json_file);
    jf << R"({
  "Server": {
    "children": {
      "Config": {
        "children": {
          "Provider": {
            "children": {
              "Grpc": {
                "children": {
                  "Address": { "datatype": "string", "default": "localhost:50051", "type": "attribute" }
                },
                "type": "branch"
              }
            },
            "type": "branch"
          }
        },
        "type": "branch"
      }
    },
    "type": "branch"
  }
})";
    jf.close();

    const std::string him_file = temp_dir + "/test_provider.him";
    std::ofstream hf(him_file);
    hf << "HIM:\n"
       << "  type: branch\n"
       << "  description: test\n"
       << "HIM.Server:\n"
       << "  type: direct\n"
       << "  domain: Server.Capabilities.ResourceData\n"
       << "  version: 0.1\n"
       << "  local: " << json_file << "\n"
       << "  description: Server tree\n";
    hf.close();

    auto tree = std::make_shared<viss::VSSTree>(him_file);
    ASSERT_TRUE(tree->isValid());
    auto& config = ConfigManager::getInstance();

    unsetenv("VISS_PROVIDER_GRPC_ADDRESS");
    config.initializeFromTree(tree);
    EXPECT_EQ(config.provider.grpcAddress, "localhost:50051");

    setenv("VISS_PROVIDER_GRPC_ADDRESS", "172.16.10.68:50052", 1);
    config.initializeFromTree(tree);
    EXPECT_EQ(config.provider.grpcAddress, "172.16.10.68:50052");

    // 빈 값은 설정 파일 값을 쓴다 (compose 가 `VAR=` 로 비워 넘기는 경우).
    setenv("VISS_PROVIDER_GRPC_ADDRESS", "", 1);
    config.initializeFromTree(tree);
    EXPECT_EQ(config.provider.grpcAddress, "localhost:50051");

    unsetenv("VISS_PROVIDER_GRPC_ADDRESS");
    system(("rm -rf " + temp_dir).c_str());
}
