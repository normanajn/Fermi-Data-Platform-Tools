// test_helper.cpp - small driver for tests/python/test_security.py.
//   fdp-test-helper cancel_put  LOCAL REMOTE     put --replace with the cancel flag already set
//   fdp-test-helper cancel_get  REMOTE LOCAL     get --force with the cancel flag already set
//   fdp-test-helper tpc_cancel  SRC DST          cancel a third-party copy after 200 ms
// With $FDP_HELPER_ARGV_LOG set it writes its arguments there, one per line,
// and exits 3 (stand-in for htgettoken).
#include <fdp/fdp.hpp>
#include <fdp/tpc.hpp>

#include <atomic>
#include <chrono>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <string>
#include <thread>

int main(int argc, char **argv) {
    if (const char *log = std::getenv("FDP_HELPER_ARGV_LOG")) {
        std::ofstream out(log, std::ios::binary);
        for (int i = 1; i < argc; ++i) out << argv[i] << "\n";
        std::cout << "helper output\n";
        return 3;
    }
    if (argc != 4) return 2;
    const std::string mode = argv[1];
    try {
        fdp::Client client(fdp::Config::load());
        client.tokens().set_login_mode(false, false, false);
        std::atomic<bool> cancel{true};
        if (mode == "cancel_put" || mode == "cancel_get") {
            fdp::TransferOptions o;
            o.replace = true;
            o.cancel = &cancel;
            auto r = mode == "cancel_put" ? client.put({argv[2]}, argv[3], o) : client.get({argv[2]}, argv[3], o);
            std::cout << r.to_json() << "\n";
        } else if (mode == "tpc_cancel") {
            cancel = false;
            fdp::TpcOptions o;
            o.cancel = &cancel;
            auto t0 = std::chrono::steady_clock::now();
            std::thread timer([&] {
                std::this_thread::sleep_for(std::chrono::milliseconds(200));
                cancel = true;
            });
            auto item = fdp::third_party_copy(client, argv[2], argv[3], o);
            auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
            timer.join();
            std::cout << "{\"ms\": " << ms << ", \"code\": " << item.code << "}\n";
        } else {
            return 2;
        }
    } catch (const std::exception &e) {
        std::cerr << e.what() << "\n";
        return 1;
    }
    return 0;
}
