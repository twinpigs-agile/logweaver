// File: examples/logger.cpp
// SPDX-License-Identifier: Apache-2.0
#include <logweaver/logger.hpp>

#include <array>

int main()
{
    using namespace logweaver;
    write(Severity::info, "example", "Started");
    const std::array packet{std::byte{0}, std::byte{1}, std::byte{0}, std::byte{255}};
    const auto status = write(Severity::debug, "example", "Packet received",
                              {"application/octet-stream", packet});
    return status == Status::ok ? 0 : 1;
}
