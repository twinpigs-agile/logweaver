// File: src/storage/storage.cpp
// SPDX-License-Identifier: Apache-2.0
#include "storage.hpp"
#include "config.hpp"
#include "../platform/clock.hpp"
#include "../platform/paths.hpp"
#include "../platform/process.hpp"
#include "../ringbuffer/storageformat.hpp"

#include <array>
#include <cstring>
#include <fstream>
#include <limits>
#include <stdexcept>
#include <string_view>
#include <utility>


namespace logweaver::impl {

#ifdef LOGWEAVER_STORAGE_TESTING
    namespace fault {
        platform::OffsetProvider offset_provider() noexcept;
        void storage_checkpoint(const char* stage, MutableBlob bytes);
    }
#endif

    namespace {

        namespace fs = std::filesystem;
        using NativeView = std::basic_string_view<fs::path::value_type>;
        constexpr auto staging_suffix = ".lw-init-";
        constexpr auto data_filename = "events.lw";

        fs::path lock_path(fs::path path)
        {
            path += ".lw-lock";
            return path;
        }

        // Accept only the two canonical decimal halves emitted by new_uuid().
        // Work with native characters so unrelated filenames need no conversion.
        bool staging_id(NativeView text, Uuid& id)
        {
            const auto number = [&](std::uint64_t& value) {
                if (text.empty() || text.front() < '1' || text.front() > '9')
                    return false;
                while (!text.empty() && text.front() >= '0' && text.front() <= '9') {
                    const auto digit = text.front() - '0';
                    if (value > (std::numeric_limits<std::uint64_t>::max() - digit) / 10)
                        return false;
                    value = value * 10 + digit;
                    text.remove_prefix(1);
                }
                return true;
            };

            if (!number(id.high) || text.empty() || text.front() != '-')
                return false;
            text.remove_prefix(1);
            return number(id.low) && text.empty() &&
                   (id.high & 0xF000) == 0x4000 && (id.low >> 62) == 2;
        }

        // An interrupted exclusive create can leave an empty file, a newly
        // sized file or a partly published header. Once the identity has
        // been published, it must agree with the UUID in the filename.
        bool staging_contents(const fs::directory_entry& entry, Uuid id)
        {
            std::error_code error;
            const auto size = entry.file_size(error);
            if (error)
                return false;
            if (!size)
                return true;
            if (size < storage::overhead(1) + RingBuffer::minimum_size)
                return false;

            std::array<std::byte, storage::fixed_size> header{};
            std::ifstream input(entry.path(), std::ios::binary);
            if (!input.read(reinterpret_cast<char*>(header.data()), header.size()))
                return false;
            const auto signature = read_at<std::uint64_t>(header, 0);
            if (signature != storage::Config::magic) {
                // Before publication each byte is either zero or its final value.
                const auto magic = storage::Config::magic;
                for (std::size_t i = 0; i < sizeof(magic); ++i)
                    if (header[i] != std::byte{} && header[i] != static_cast<std::byte>(magic >> (8 * i)))
                        return false;
            }
            storage::Metadata metadata;
            read_header(storage::metadata_bytes(Blob{header}, 0), metadata);
            return metadata.signature != storage::Metadata::magic ||
                   (metadata.uuid_high == id.high && metadata.uuid_low == id.low);
        }

        // The storage mutex excludes live creators of this file. Cleanup is
        // best effort so lack of directory listing or delete rights cannot
        // block an otherwise valid open. Never follow links or recurse.
        void cleanup_staging(const fs::path& path)
        {
            auto prefix = path.filename();
            prefix += staging_suffix;
            std::error_code error;
            for (fs::directory_iterator it(path.parent_path(), error), end;
                 !error && it != end; it.increment(error)) {
                const auto& candidate = it->path();
                const auto filename = candidate.filename();
                const NativeView name{filename.native()};
                Uuid id{};
                if (!name.starts_with(prefix.native()) || !staging_id(name.substr(prefix.native().size()), id))
                    continue;

                std::error_code status;
                if (!fs::is_regular_file(it->symlink_status(status)) || it->hard_link_count(status) != 1)
                    continue;
                // A separately opened storage may itself have a staging-like name.
                if (fs::symlink_status(lock_path(candidate), status).type() == fs::file_type::not_found &&
                    staging_contents(*it, id))
                    fs::remove(candidate, status);
            }
        }

        fs::path canonical_path(const fs::path& path)
        {
            if (path.empty() || path.native().find(fs::path::value_type{}) != fs::path::string_type::npos)
                throw std::invalid_argument("Invalid storage path");
            auto full = fs::weakly_canonical(fs::absolute(path));
            if (full.filename().empty() || full.extension() == ".lw-lock")
                throw std::invalid_argument("Reserved storage path");
            return full;
        }

        void check(RingError error)
        {
            if (error != RingError::none)
                throw StorageError(error);
        }

        void check_lock(const NamedMutex::Guard& guard)
        {
            if (!guard.owns_lock())
                throw std::system_error(guard.error(), "lock storage");
        }

        void create(const fs::path& path, RingBuffers::Sizes sizes, const ClockMetadata& clock,
                    const SeverityMapping& mapping, const platform::OffsetSchedule& offsets)
        {
            const auto length = RingBuffers::required_size(sizes);
            if (!length)
                throw std::invalid_argument("A valid partition is required for new storage");

            const auto id = platform::new_uuid();
            auto temporary = path;
            temporary += staging_suffix + std::to_string(id.high) + "-" + std::to_string(id.low);
            MappedFile staging;
            if (!staging.open(temporary, *length))
                throw std::runtime_error("Cannot create storage staging file");

            try {
#ifdef LOGWEAVER_STORAGE_TESTING
                fault::storage_checkpoint("creating", staging.bytes());
#endif
                RingBuffers fresh{staging.bytes()};
                check(fresh.initialize(sizes, {id, clock}, mapping));
                fresh.publish_offsets(offsets);
                check(fresh.validate());
                staging.flush();
#ifdef LOGWEAVER_STORAGE_TESTING
                fault::storage_checkpoint("publishing", staging.bytes());
#endif
                staging.close();
                MappedFile::publish(temporary, path);
            } catch (...) {
                staging.close();
                std::error_code ignored;
                fs::remove(temporary, ignored);
                throw;
            }
        }

    } // namespace

    void RecoveryReport::capture(std::string_view text) noexcept
    {
        constexpr auto limit = sizeof(message) - 1;
        auto size = text.size();
        if (size > limit) {
            size = limit - 3;
            while (size && (static_cast<unsigned char>(text[size]) & 0xc0) == 0x80)
                --size;
        }
        if (size)
            std::memcpy(message, text.data(), size);
        if (size < text.size()) {
            std::memcpy(message + size, "...", 3);
            size += 3;
        }
        message[size] = '\0';
        kind = Kind::unavailable;
    }

    Storage Storage::open_default(RecoveryReport* report)
    {
        const auto paths = platform::resolve_paths();
        fs::create_directories(paths.data_dir);
        return Storage{CanonicalPath{canonical_path(paths.data_dir / data_filename),
                                     paths.config_dir / "logweaver.conf"}, {}, std::nullopt, report};
    }

    Storage Storage::open_default(RingBuffers::Sizes sizes, std::optional<SeverityMapping> mapping)
    {
        const auto paths = platform::resolve_paths();
        if (!sizes.empty())
            fs::create_directories(paths.data_dir);
        return Storage{paths.data_dir / data_filename, sizes, mapping};
    }

    Storage Storage::open_existing()
    {
        return Storage{platform::resolve_paths().data_dir / data_filename};
    }

    Storage::Storage(const fs::path& path, RingBuffers::Sizes sizes, std::optional<SeverityMapping> mapping,
                     RecoveryReport* report)
        : Storage(CanonicalPath{canonical_path(path)}, sizes, mapping, report)
    {}

    Storage::Storage(CanonicalPath path, RingBuffers::Sizes sizes, std::optional<SeverityMapping> mapping,
                     RecoveryReport* report)
        : mutex_(NamedMutex::File{lock_path(path.value)}),
          sizes_(sizes.begin(), sizes.end()), mapping_(mapping)
    {
        if (!sizes_.empty() && mapping_ && !valid_mapping(*mapping_, sizes_.size()))
            throw std::invalid_argument("Invalid severity mapping");

        // Prepare speculatively before taking the interprocess lock. The
        // published copy may be newer by the time the mapping becomes ours.
#ifdef LOGWEAVER_STORAGE_TESTING
        const auto provider = fault::offset_provider();
#else
        const auto provider = platform::system_provider();
#endif
        const auto initial = provider ? platform::prepare_offsets(platform::unix_seconds(), provider) :
                                        platform::OffsetSchedule{};
        auto guard = mutex_.lock();
        check_lock(guard);
        cleanup_staging(path.value);
        const auto clock = platform::sample_clock();
        if (!file_.open(path.value)) {
            // Only the creator reads external settings. A concurrent opener
            // sees the published partition under the same storage mutex.
            if (!path.config_file.empty()) {
                auto config = StorageConfig::load(path.config_file);
                sizes_ = std::move(config.sizes);
                mapping_ = config.mapping;
            }
            if (sizes_.empty())
                throw std::system_error(std::make_error_code(std::errc::no_such_file_or_directory),
                                        "open storage");
            create(path.value, sizes_, clock, mapping_.value_or(SeverityMapping{}), initial);
            if (!file_.open(path.value))
                throw std::runtime_error("Published storage disappeared");
        }

        buffers_ = RingBuffers{file_.bytes()};
        guard.require_recovery();
        recover(0, report);

        // Validation or repair succeeded. A caller supplying a different
        // configuration does not make the file inconsistent.
        const auto mismatch = [&] {
            guard.complete_recovery();
            throw std::invalid_argument("Storage configuration mismatch");
        };

        // Retain the original configuration for later owner-death recovery.
        const auto count = buffers_.size();
        if (!count)
            throw StorageError(RingError::invalid_configuration);
        if (!sizes_.empty() && sizes_.size() != *count)
            mismatch();
        const bool discover = sizes_.empty();
        sizes_.reserve(*count);
        for (std::size_t i = 0; i < *count; ++i) {
            const auto reader = buffers_.buffer(i);
            if (!reader)
                throw std::runtime_error("Invalid storage partition");
            const auto size = reader->capacity() + RingHeader::serialized_size;
            if (discover)
                sizes_.push_back(size);
            else if (sizes_[i] != size)
                mismatch();
        }

        const auto stored = buffers_.severity_mapping();
        if (!stored)
            throw StorageError(RingError::invalid_configuration);
        if (mapping_ && mapping_ != stored)
            mismatch();
        mapping_ = stored;

        const auto previous = buffers_.metadata();
        if (!previous)
            throw std::runtime_error("Missing storage identity");
        if (previous->clock.boot_id != clock.boot_id)
            check(buffers_.update_clock(clock));
        const auto now = platform::unix_seconds();
        if (now >= 0) {
            const auto utc = static_cast<std::uint64_t>(now) * platform::second_ns;
            if (initial.at(utc) != platform::unknown_offset && buffers_.offsets().at(utc) == platform::unknown_offset)
                buffers_.publish_offsets(initial);
        }
        guard.complete_recovery();
    }

    bool Storage::report(RingBuffers& buffers, std::string_view message) noexcept
    {
        try {
            const auto metadata = buffers.metadata();
            if (metadata) {
                const auto process = platform::process_info();
                const LogEntry entry{
                    .time_base = metadata->clock.time_base,
                    .monotonic_ns = platform::monotonic_ns(),
                    .pid = process.pid,
                    .tid = platform::thread_id(),
                    .hostname = process.hostname,
                    .process = process.name,
                    .tag = "logweaver",
                    .message = message
                };
                return static_cast<bool>(buffers.write_system(entry, false));
            }
        } catch (...) {
            // Do not turn a failed diagnostic into another recovery attempt.
        }
        return false;
    }

    void Storage::verify(counter_t floor, RecoveryReport* report)
    {
        auto guard = mutex_.lock();
        check_lock(guard);
        guard.require_recovery();
        recover(floor, report);
        guard.complete_recovery();
    }

    void Storage::recover(counter_t floor, RecoveryReport* output)
    {
        const auto error = buffers_.validate();
        if (error == RingError::none) {
            recovery_failed_ = false;
            if (floor)
                check(buffers_.advance_counter(floor));
            return;
        }
#ifdef LOGWEAVER_STORAGE_TESTING
        fault::storage_checkpoint("recovering", file_.bytes());
#endif
        const auto before = buffers_.counter();
        auto available = buffers_.total_count();
        std::vector<RepairResult> details;
        CollectionRepair result;
        const auto check_repair = [&](RingError status) {
            if (status != RingError::none) {
                result.error = status;
                throw StorageError(status, true);
            }
        };
        try {
            if (error == RingError::unsupported_version)
                check_repair(error);
            try {
                details.resize(buffers_.repair_count(sizes_));
            } catch (...) {
                // Per-ring details are optional. Repair still returns totals.
            }
            result = buffers_.repair(sizes_, mapping_, details);
            check_repair(result.error);
            if (!available && result.discarded_known)
                available = result.recovered + result.discarded;
            check_repair(buffers_.advance_counter(floor));
        } catch (...) {
            if (!recovery_failed_ && output) {
                output->kind = RecoveryReport::Kind::failed;
                output->reason = error;
                output->error = result.error;
                output->checked = result.buffers;
            }
            recovery_failed_ = true;
            throw;
        }
        recovery_failed_ = false;
        const auto report_repair = [this, output](std::string_view message) noexcept {
            if (!report(buffers_, message) && output)
                output->capture(message);
        };
        try {
            const auto reason = [error] {
                switch (error) {
                case RingError::invalid_state: return "invalid state";
                case RingError::corrupted_record: return "record/CRC";
                case RingError::corrupted_link: return "record link";
                case RingError::configuration_lost: return "configuration";
                case RingError::recovery_required: return "interrupted update";
                default: return "metadata";
                }
            };
            const auto number = [](auto value) { return value ? std::to_string(*value) : "unknown"; };
            std::string message = std::string("storage repaired reason=") + reason() +
                " available=" + number(available) + " recovered=" + std::to_string(result.recovered) +
                " discarded=" + (result.discarded_known ? std::to_string(result.discarded) : "unknown") +
                " counter=" + number(before) + "->" + number(buffers_.counter()) +
                " affected_rings=" + std::to_string(result.affected);
            if (result.configuration_restored) message += " configuration restored";
            if (result.metadata_restored) message += " metadata restored";
            for (std::size_t i = 0; i < details.size(); ++i) {
                const auto& ring = details[i];
                if (ring.repaired)
                    message += " ring=" + std::to_string(i) + " recovered=" + std::to_string(ring.recovered) +
                               " discarded=" + (ring.state_lost ? "unknown" : std::to_string(ring.discarded));
            }
            // Never displace a surviving record merely to report its recovery.
            report_repair(message);
        } catch (...) {
            report_repair("storage repaired (details unavailable)");
        }
    }

    inline Storage::Access::Access(Storage& storage, RecoveryReport* report)
        : guard_(storage.mutex_.lock()), buffers_(storage.buffers_)
    {
        check_lock(guard_);
        if (was_abandoned()) {
            storage.recover(0, report);
            guard_.complete_recovery();
        }
#ifdef LOGWEAVER_STORAGE_TESTING
        fault::storage_checkpoint("locked", storage.file_.bytes());
#endif
    }

    Storage::Access Storage::lock() { return Access(*this, nullptr); }
    Storage::Access Storage::lock(RecoveryReport& report) { return Access(*this, &report); }

} // namespace logweaver::impl
