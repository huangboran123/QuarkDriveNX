#include <cstdlib>
#include <iostream>

#include "qdnx_startup.hpp"
#include "qdnx_wire.hpp"

#define REQUIRE(test) do { if (!(test)) { std::cerr << __LINE__ << ": " #test "\n"; std::exit(1); } } while (0)

int main() {
    using namespace qdnx;
    constexpr std::uint32_t AlreadyInitialized = 0x0f59;
    constexpr std::uint32_t ServiceUnavailable = 0x1234;
    bool installed = true;
    auto probe = [&] { return installed; };
    unsigned calls = 0;
    auto initialize = [&]() -> std::uint32_t {
        ++calls;
        if (installed) return AlreadyInitialized;
        installed = true;
        return 0;
    };

    // 0.3.2-ui.1 called initialize even after Borealis had registered soc:.
    REQUIRE(initialize() == AlreadyInitialized);
    calls = 0;
    REQUIRE(reuseOrInitializeSockets(probe, initialize) == 0);
    REQUIRE(calls == 0);

    // A failed or absent platform hook still allows one attempt with the default config.
    installed = false;
    REQUIRE(reuseOrInitializeSockets(probe, initialize) == 0);
    REQUIRE(installed && calls == 1);
    REQUIRE(reuseOrInitializeSockets(probe, initialize) == 0);
    REQUIRE(calls == 1);

    installed = false;
    const auto code = reuseOrInitializeSockets(probe, [&]() {
        ++calls;
        return ServiceUnavailable;
    });
    REQUIRE(code == ServiceUnavailable);
    REQUIRE(!installed && calls == 2);
    REQUIRE(explain({Error::SocketStartup, 0, code}) == "本机 Socket 服务初始化失败（NX 0x00001234）");
    REQUIRE(explain({Error::HttpStartup, 0, 2}) == "HTTP 组件初始化失败（curl 2）");
    REQUIRE(explain({Error::HttpStartup}) == "HTTP 组件初始化失败");
    REQUIRE(explain({Error::ThreadCreate, 0, code}) == "无法创建后台工作线程（NX 0x00001234）");
    REQUIRE(explain({Error::ThreadStart, 0, code}) == "无法启动后台工作线程（NX 0x00001234）");
}
