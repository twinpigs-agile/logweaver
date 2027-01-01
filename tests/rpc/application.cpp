// File: tests/rpc/application.cpp
// SPDX-License-Identifier: GPL-3.0-only
#include <logweaver/logger.hpp>
#include <array>
#include <chrono>
#include <iostream>
#include <string>
#include <thread>

using namespace std::chrono;
static auto now()
{
    return duration_cast<nanoseconds>(steady_clock::now().time_since_epoch()).count();
}

int main(int argc, char** argv)
{
    if (argc != 4 || logweaver::initialize() != logweaver::Status::ok)
        return 2;
    std::string name = argv[1];
    int count = std::stoi(argv[2]), interval = std::stoi(argv[3]);
    std::array packet{std::byte{0}, std::byte{255}, std::byte{1}, std::byte{0}};
    for (int i = 0; i < count; ++i) {
        auto id = name + "-" + std::to_string(i);
        auto begin = now();
        auto result =
            logweaver::write(logweaver::Severity::info, name == "seed" ? "seed" : "n2", id, {"binary", packet});
        auto end = now();
        if (result != logweaver::Status::ok)
            return 1;
        if (name != "seed")
            std::cout << id << " " << begin << " " << end << '\n';
        if (interval)
            std::this_thread::sleep_for(milliseconds(interval));
    }
}
