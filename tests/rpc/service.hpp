// File: tests/rpc/service.hpp
// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "worker.hpp"
#include <kj/async-io.h>
namespace logweaver::impl::rpc
{
    struct Metrics {
        unsigned active{}, observers{}, pushes{}, drains{}, finished{}, aborted{};
    };
    wire::LogReader::Client service(Pool&, kj::Timer&, Metrics&);
} // namespace logweaver::impl::rpc
