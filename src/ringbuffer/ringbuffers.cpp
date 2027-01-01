// File: src/ringbuffer/ringbuffers.cpp
// SPDX-License-Identifier: Apache-2.0
#include "ringbuffers.hpp"
#include "storageformat.hpp"
#include "../platform/storageextent.hpp"

#include <algorithm>
#include <array>
#include <limits>


namespace logweaver::impl {

    namespace {

        using Sizes = RingBuffers::Sizes;

        using namespace storage;
        constexpr auto maximum = std::numeric_limits<counter_t>::max();


        template<class Header>
        void publish(MutableBlob bytes, const Header& header) noexcept
        {
            constexpr auto length = Header::Layout::size;
            constexpr auto end = Header::Layout::template offset<&Header::crc>();
            std::array<std::byte, length> encoded{};

            write_header(encoded, header);
            write_at(encoded, end, crc32(Blob{encoded}.first(end)));
            if constexpr (std::same_as<Header, Metadata>) {
                // Reformat invalidates both signatures. Restoring one before
                // replacing the body could resurrect the previous UUID and
                // its still-valid CRC on an interrupted publication.
                constexpr auto prefix = sizeof(Metadata::signature);
                store_bytes(bytes.data() + prefix, encoded.data() + prefix, length - prefix);
                store_bytes(bytes.data(), encoded.data(), prefix);
                return;
            }
            store_bytes(bytes.data(), encoded.data(), length);
        }


        template<class Header>
        bool decode(Blob bytes, Header& header) noexcept
        {
            constexpr auto end = Header::Layout::template offset<&Header::crc>();

            read_header(bytes, header);
            return header.crc == crc32(bytes.first(end));
        }


        Metadata encode_metadata(StorageMetadata value, std::uint64_t generation,
                                 const Config& config) noexcept
        {
            const auto& clock = value.clock;
            return {Metadata::magic, generation, value.storage_uuid.high, value.storage_uuid.low,
                    clock.boot_id.high, clock.boot_id.low, clock.time_base, clock.timer_frequency,
                    std::bit_cast<std::uint64_t>(clock.correction_ns),
                    clock.correction_monotonic_ns, config.generation, config.crc};
        }


        StorageMetadata unpack(const Metadata& info) noexcept
        {
            return {{info.uuid_high, info.uuid_low},
                    {{info.boot_high, info.boot_low}, info.time_base, info.timer_frequency,
                     std::bit_cast<std::int64_t>(info.correction_ns), info.correction_monotonic_ns}};
        }


        // A torn publication can leave two different clock generations.
        // Only the clock may differ. Never choose between competing identities.
        RingError select_metadata(Blob memory, Metadata& selected, std::size_t& stale) noexcept
        {
            if (memory.size() < 2 * fixed_size)
                return RingError::buffer_too_small;

            Metadata copies[2];
            bool valid[2]{};
            for (std::size_t i = 0; i < 2; ++i) {
                auto& info = copies[i];
                if (!decode(metadata_bytes(memory, i), info))
                    continue;
                if (info.signature != Metadata::magic &&
                    (info.signature << 8) == (Metadata::magic << 8))
                    return RingError::unsupported_version;
                valid[i] = info.signature == Metadata::magic && info.generation && info.config_generation &&
                           (info.uuid_high || info.uuid_low) && info.timer_frequency;
            }

            if (!valid[0] && !valid[1])
                return RingError::metadata_lost;

            if (valid[0] && valid[1]) {
                const auto& a = copies[0];
                const auto& b = copies[1];
                if (a == b) {
                    selected = a;
                    return RingError::none;
                }
                if (a.uuid_high != b.uuid_high || a.uuid_low != b.uuid_low ||
                    a.config_generation != b.config_generation || a.config_crc != b.config_crc ||
                    a.generation == b.generation)
                    return RingError::metadata_lost;
            }

            stale = !valid[0] || (valid[1] && copies[1].generation > copies[0].generation) ? 0 : 1;
            selected = copies[1 - stale];
            return RingError::recovery_required;
        }


        RingError checked_metadata(Blob memory, const Config& config, Metadata& info) noexcept
        {
            std::size_t stale{};
            const auto error = select_metadata(memory, info, stale);
            if (error != RingError::none)
                return error;
            if (info.config_crc != config.crc || info.config_generation != config.generation)
                return RingError::invalid_configuration;
            return RingError::none;
        }


        bool fits(std::size_t size, std::uint64_t count) noexcept
        {
            return count && size >= overhead(0) &&
                   count <= (size - overhead(0)) /
                       (2 * descriptor_size + RingBuffer::minimum_size);
        }


        RingError read_config(
            Blob memory,
            std::size_t copy,
            Config& config
        ) noexcept
        {
            if (memory.size() < 2 * fixed_size)
                return RingError::buffer_too_small;

            // The original collection signature had a shorter header.
            // Recognize it without ever interpreting its record layout.
            if (!copy && read_at<std::uint64_t>(memory, 0) == 0x015445535657474CULL &&
                read_at<std::uint32_t>(memory, 28) == crc32(memory.first(28)))
                return RingError::unsupported_version;

            const auto v4 = block(memory, copy, 0, 40);
            if (read_at<std::uint64_t>(v4, 0) == 0x045445535657474CULL &&
                read_at<std::uint32_t>(v4, 36) == crc32(v4.first(36)))
                return RingError::unsupported_version;

            if (!decode(config_bytes(memory, copy), config))
                return RingError::configuration_lost;

            if (config.signature != Config::magic) {
                if ((config.signature << 8) == (Config::magic << 8))
                    return RingError::unsupported_version;

                return RingError::configuration_lost;
            }

            if (!config.generation || config.total != memory.size() || !fits(memory.size(), config.count) ||
                !valid_mapping(config.mapping, config.count))
                return RingError::configuration_lost;

            return RingError::none;
        }


        RingError configuration(Blob memory, Config& config) noexcept
        {
            Config other;
            const auto first = read_config(memory, 0, config);
            const auto second = read_config(memory, 1, other);

            if (first == RingError::unsupported_version ||
                second == RingError::unsupported_version)
                return RingError::unsupported_version;

            if (first != RingError::none)
                return first;

            if (second != RingError::none || config != other)
                return RingError::configuration_lost;

            return RingError::none;
        }


        constexpr auto descriptor_fields =
            Descriptor::Layout::offset<&Descriptor::crc>();


        // Exclude the individual checksums from the configuration checksum.
        std::uint32_t table_checksum(Blob bytes) noexcept
        {
            Crc32 crc;

            while (bytes.size() >= descriptor_size) {
                crc.append(bytes.first(descriptor_fields));
                bytes = bytes.subspan(descriptor_size);
            }

            return crc.value();
        }


        bool valid_table(
            MutableBlob memory,
            const Config& config,
            std::size_t copy
        ) noexcept
        {
            const auto bytes = table(memory, config.count, copy);

            if (table_checksum(bytes) != config.table_crc)
                return false;

            auto offset = data_offset(config.count);

            for (std::size_t index = 0; index < config.count; ++index) {
                Descriptor item;

                if (!decode(bytes.subspan(index * descriptor_size), item) ||
                    item.offset != offset || item.size < RingBuffer::minimum_size ||
                    item.size > memory.size() - trailer_size(config.count) - offset)
                    return false;

                offset += item.size;
            }

            return true;
        }


        MutableBlob checked_region(
            MutableBlob memory,
            const Config& config,
            std::size_t index
        ) noexcept
        {
            if (index >= config.count)
                return {};

            Descriptor first;
            Descriptor second;
            const auto start = index * descriptor_size;

            if (!decode(table(memory, config.count, 0).subspan(start), first) ||
                !decode(table(memory, config.count, 1).subspan(start), second) ||
                first != second || first.offset < data_offset(config.count) ||
                first.offset > memory.size() - trailer_size(config.count) || first.size < RingBuffer::minimum_size ||
                first.size > memory.size() - trailer_size(config.count) - first.offset)
                return {};

            return memory.subspan(first.offset, first.size);
        }


        // Also reject a validly encoded descriptor shifted into its neighbor.
        // Checking only adjacent boundaries keeps the write path constant time.
        MutableBlob region(
            MutableBlob memory,
            const Config& config,
            std::size_t index
        ) noexcept
        {
            auto selected = checked_region(memory, config, index);

            if (selected.empty())
                return {};

            if (index == 0) {
                if (selected.data() != memory.data() + data_offset(config.count))
                    return {};
            } else {
                const auto left = checked_region(memory, config, index - 1);

                if (left.empty() || left.data() + left.size() != selected.data())
                    return {};
            }

            if (index + 1 < config.count) {
                const auto right = checked_region(memory, config, index + 1);

                if (right.empty() || selected.data() + selected.size() != right.data())
                    return {};
            }

            return selected;
        }


        Config make_config(std::size_t total, Sizes sizes, std::uint64_t generation,
                           const SeverityMapping& mapping) noexcept
        {
            Crc32 crc;
            auto offset = data_offset(sizes.size());

            for (auto size : sizes) {
                std::array<std::byte, descriptor_size> bytes{};
                write_header(bytes, Descriptor{offset, size});
                crc.append(Blob{bytes}.first(descriptor_fields));
                offset += size;
            }

            Config config{Config::magic, total, sizes.size(), generation, crc.value(), mapping};
            std::array<std::byte, config_size> bytes{};
            write_header(bytes, config);
            config.crc = crc32(Blob{bytes}.first(Config::Layout::offset<&Config::crc>()));
            return config;
        }


        void configure(MutableBlob memory, Sizes sizes, const Config& config) noexcept
        {
            for (std::size_t copy = 0; copy < 2; ++copy) {
                auto bytes = table(memory, sizes.size(), copy);
                auto offset = data_offset(sizes.size());

                for (std::size_t index = 0; index < sizes.size(); ++index) {
                    publish(bytes.subspan(index * descriptor_size),
                            Descriptor{offset, sizes[index]});
                    offset += sizes[index];
                }

                publish(config_bytes(memory, copy), config);
            }
        }


        std::optional<counter_t> watermark(Blob memory, std::size_t copy) noexcept
        {
            Global state;

            if (memory.size() < 2 * fixed_size ||
                !decode(state_bytes(memory, copy), state) ||
                state.signature != Global::magic || state.generation != state.counter)
                return std::nullopt;

            return state.counter;
        }

        bool unsupported_counter(Blob memory) noexcept
        {
            if (memory.size() < 2 * fixed_size)
                return false;
            for (auto side : {0, 1}) {
                const auto bytes = state_bytes(memory, side);
                const auto signature = read_at<std::uint64_t>(bytes, 0);
                Global state;
                if (signature != Global::magic && (signature << 8) == (Global::magic << 8) &&
                    decode(bytes, state))
                    return true;
            }
            return false;
        }

    } // namespace


    std::optional<std::size_t> RingBuffers::required_size(Sizes sizes, std::size_t limit) noexcept
    {
        limit = std::min(limit, maximum_storage_size);

        if (!fits(limit, sizes.size()))
            return std::nullopt;

        auto total = overhead(sizes.size());

        for (auto size : sizes) {
            if (size < RingBuffer::minimum_size || size > limit - total)
                return std::nullopt;

            total += size;
        }

        return total;
    }


    RingError RingBuffers::initialize(Sizes sizes, StorageMetadata metadata, SeverityMapping mapping) noexcept
    {
        const auto required = required_size(sizes);

        if (!required || !valid_mapping(mapping, sizes.size()) || overlaps(buffer_, std::as_bytes(sizes)) ||
            metadata.storage_uuid == Uuid{} || !metadata.clock.timer_frequency)
            return RingError::invalid_configuration;

        if (*required > buffer_.size())
            return RingError::buffer_too_small;

        // A partition is immutable until explicitly reformatted. A reformat
        // starts a new configuration generation even for identical sizes.
        std::uint64_t generation{};
        for (auto side : {0, 1}) {
            Config prior;
            if (read_config(buffer_, side, prior) == RingError::none)
                generation = std::max(generation, prior.generation);
        }
        if (generation == maximum)
            return RingError::generation_overflow;

        // Retire both old identities before touching any ring. If destructive
        // initialization stops halfway, repair cannot bind a partial format
        // to either the old or the new identity.
        for (auto side : {0, 1})
            write_at(metadata_bytes(buffer_, side), 0, std::uint64_t{});
        const auto config = make_config(buffer_.size(), sizes, generation + 1, mapping);
        configure(buffer_, sizes, config);
        reserve(buffer_, 0);
        publish(schedule_bytes(buffer_), ScheduleFrame{});

        auto offset = data_offset(sizes.size());

        for (auto size : sizes) {
            RingBuffer ring{buffer_.subspan(offset, size)};
            const auto error = ring.initialize();

            if (error != RingError::none)
                return error;

            offset += size;
        }

        const auto info = encode_metadata(metadata, 1, config);
        for (auto side : {0, 1})
            publish(metadata_bytes(buffer_, side), info);
        return RingError::none;
    }


    platform::OffsetSchedule RingBuffers::offsets() const noexcept
    {
        ScheduleFrame frame;
        if (buffer_.size() < overhead(0) || !decode(schedule_bytes(buffer_), frame) || !frame.valid())
            return {};
        return frame;
    }

    void RingBuffers::publish_offsets(const platform::OffsetSchedule& schedule) noexcept
    {
        Config config;
        if (configuration(buffer_, config) == RingError::none)
            publish(schedule_bytes(buffer_), ScheduleFrame{schedule});
    }

    std::optional<SeverityMapping> RingBuffers::severity_mapping() const noexcept
    {
        Config config;
        Metadata info;
        if (configuration(buffer_, config) != RingError::none ||
            checked_metadata(buffer_, config, info) != RingError::none)
            return std::nullopt;
        return config.mapping;
    }


    std::optional<StorageMetadata> RingBuffers::metadata() const noexcept
    {
        Config config;
        Metadata info;
        if (configuration(buffer_, config) != RingError::none ||
            checked_metadata(buffer_, config, info) != RingError::none)
            return std::nullopt;
        return unpack(info);
    }


    RingError RingBuffers::update_clock(ClockMetadata clock) noexcept
    {
        if (!clock.timer_frequency)
            return RingError::invalid_configuration;
        Config config;
        Metadata info;
        if (const auto error = configuration(buffer_, config); error != RingError::none)
            return error;
        if (const auto error = checked_metadata(buffer_, config, info); error != RingError::none)
            return error;
        if (info.generation == maximum)
            return RingError::generation_overflow;

        const auto next = encode_metadata({{info.uuid_high, info.uuid_low}, clock},
                                          info.generation + 1, config);
        publish(metadata_bytes(buffer_, 0), next);
        publish(metadata_bytes(buffer_, 1), next);
        return RingError::none;
    }


    std::optional<std::size_t> RingBuffers::size() const noexcept
    {
        Config config;

        if (configuration(buffer_, config) != RingError::none)
            return std::nullopt;

        // read_config checked the descriptor and minimum ring footprint
        // against the native window before this conversion.
        return static_cast<std::size_t>(config.count);
    }


    std::optional<RingReader> RingBuffers::buffer(std::size_t index) const noexcept
    {
        Config config;

        if (configuration(buffer_, config) != RingError::none)
            return std::nullopt;

        auto memory = region(buffer_, config, index);

        if (memory.empty())
            return std::nullopt;

        return RingReader{memory};
    }


    std::optional<std::uint64_t> RingBuffers::total_count() const noexcept
    {
        const auto count = size();

        if (!count)
            return std::nullopt;

        std::uint64_t total{};

        for (std::size_t index = 0; index < *count; ++index) {
            const auto reader = buffer(index);
            const auto records = reader ? reader->count() : std::nullopt;

            if (!records || *records > maximum - total)
                return std::nullopt;

            total += *records;
        }

        return total;
    }


    std::optional<counter_t> RingBuffers::counter() const noexcept
    {
        const auto first = watermark(buffer_, 0);
        const auto second = watermark(buffer_, 1);

        return first == second ? first : std::nullopt;
    }


    // The counter doubles as generation. Both replicas must agree before
    // a normal write. No record is published until both reservations finish.
    void RingBuffers::reserve(MutableBlob bytes, counter_t counter) noexcept
    {
        const Global state{Global::magic, counter, counter};

        publish(state_bytes(bytes, 0), state);
        publish(state_bytes(bytes, 1), state);
    }


    RingError RingBuffers::advance_counter(counter_t floor) noexcept
    {
        const auto current = counter();
        if (!current)
            return RingError::recovery_required;
        if (floor > *current)
            reserve(buffer_, floor);
        return RingError::none;
    }


    WriteResult RingBuffers::write(const LogEntry& entry) noexcept
    {
        if (entry.severity == Severity::system)
            return {.error = RingError::invalid_entry};
        return write_impl(std::nullopt, entry);
    }


    WriteResult RingBuffers::write_current(LogEntry& entry) noexcept
    {
        if (entry.severity == Severity::system)
            return {.error = RingError::invalid_entry};
        return write_impl(std::nullopt, entry, &entry);
    }


    std::int16_t RingBuffers::offset_at(const LogEntry& entry) const noexcept
    {
        if (entry.monotonic_ns > maximum - entry.time_base)
            return platform::unknown_offset;
        return offsets().at(entry.time_base + entry.monotonic_ns);
    }

    WriteResult RingBuffers::write_system(LogEntry entry, bool allow_eviction) noexcept
    {
        entry.severity = Severity::system;
        if (entry.utc_offset_minutes == platform::unknown_offset)
            entry.utc_offset_minutes = offset_at(entry);
        return write_impl(std::nullopt, entry, nullptr, allow_eviction);
    }


    WriteResult RingBuffers::write(std::size_t index, const LogEntry& entry) noexcept
    {
        return write_impl(index, entry);
    }


    WriteResult RingBuffers::write_impl(std::optional<std::size_t> requested, const LogEntry& entry,
                                        LogEntry* current_entry, bool allow_eviction) noexcept
    {
        if (!valid_severity(entry.severity))
            return {.error = RingError::invalid_entry};

        Config config;
        const auto error = configuration(buffer_, config);

        if (error != RingError::none)
            return {.error = error};

        const auto index = requested ? *requested :
            static_cast<std::size_t>(config.mapping[static_cast<std::size_t>(entry.severity)]);
        if (index >= config.count)
            return {.error = RingError::invalid_index};

        Metadata info;
        if (const auto status = checked_metadata(buffer_, config, info); status != RingError::none)
            return {.error = status};

        const auto memory = region(buffer_, config, index);
        const auto current = counter();

        if (!current || memory.empty())
            return {.error = RingError::recovery_required};

        if (*current == maximum)
            return {.error = RingError::counter_overflow};

        for (auto field : entry.fields())
            if (overlaps(buffer_.first(fixed_size + schedule_size), field) || overlaps(buffer_.last(fixed_size), field))
                return {.error = RingError::overlapping_source};

        if (current_entry) {
            current_entry->time_base = info.time_base;
            current_entry->utc_offset_minutes = offset_at(entry);
        }
        return RingBuffer{memory}.write_impl(entry, *current + 1, buffer_, allow_eviction);
    }


    RingError RingBuffers::validate() const noexcept
    {
        Config config;
        const auto error = configuration(buffer_, config);

        if (error != RingError::none)
            return error;

        auto descriptors = table(buffer_, config.count, 0);
        // A byte-identical replica has the same checked CRCs and partition.
        if (!valid_table(buffer_, config, 0) ||
            !std::ranges::equal(descriptors, table(buffer_, config.count, 1)))
            return RingError::configuration_lost;

        Metadata info;
        if (const auto status = checked_metadata(buffer_, config, info); status != RingError::none)
            return status;

        if (unsupported_counter(buffer_))
            return RingError::unsupported_version;
        const auto global = counter();

        if (!global)
            return RingError::invalid_state;

        while (!descriptors.empty()) {
            Descriptor item;
            read_header(descriptors, item);
            descriptors = descriptors.subspan(descriptor_size);

            const RingBuffer ring{buffer_.subspan(item.offset, item.size)};
            const auto status = ring.validate();

            if (status != RingError::none)
                return status;

            const auto first = ring.read_state(0);
            const auto second = ring.read_state(1);

            if (!first || !second || first->counter < second->counter ||
                first->counter > *global)
                return RingError::invalid_state;
        }

        return RingError::none;
    }


    std::size_t RingBuffers::repair_count(Sizes fallback) const noexcept
    {
        auto count = fallback.size();
        for (std::size_t side : {0, 1}) {
            Config config;
            if (read_config(buffer_, side, config) == RingError::none)
                count = std::max(count, static_cast<std::size_t>(config.count));
        }
        return count;
    }


    CollectionRepair RingBuffers::repair(Sizes fallback, std::optional<SeverityMapping> mapping,
                                         std::span<RepairResult> details) noexcept
    {
        if (overlaps(buffer_, std::as_bytes(details)))
            return {.error = RingError::overlapping_source};
        if (unsupported_counter(buffer_))
            return {.error = RingError::unsupported_version};
        CollectionRepair result;
        Config copies[2]{};
        bool valid[2]{};

        for (std::size_t copy = 0; copy < 2; ++copy) {
            const auto error = read_config(buffer_, copy, copies[copy]);

            if (error == RingError::unsupported_version)
                return {.error = error};

            valid[copy] = error == RingError::none &&
                          valid_table(buffer_, copies[copy], copy);
        }

        if (!valid[0] && !valid[1] && fallback.empty())
            return {.error = RingError::configuration_lost};

        Metadata info;
        std::size_t stale{};
        const auto status = select_metadata(buffer_, info, stale);
        if (status != RingError::none && status != RingError::recovery_required)
            return {.error = status};

        // The independent identity block binds the original partition even
        // when both descriptor tables and their headers have been destroyed.
        for (std::size_t i = 0; i < 2; ++i)
            valid[i] = valid[i] && copies[i].crc == info.config_crc &&
                       copies[i].generation == info.config_generation;

        if (!valid[0] && !valid[1]) {
            if (fallback.empty())
                return {.error = RingError::configuration_lost};
            const auto required = required_size(fallback);

            if (!required || *required > buffer_.size() ||
                overlaps(buffer_, std::as_bytes(fallback)))
                return {.error = RingError::invalid_configuration};

            // A damaged descriptor table can still have a fully intact
            // configuration header. Use its mapping if none was supplied.
            if (!mapping) {
                for (std::size_t i = 0; i < 2; ++i) {
                    if (read_config(buffer_, i, copies[i]) == RingError::none &&
                        copies[i].crc == info.config_crc && copies[i].generation == info.config_generation) {
                        mapping = copies[i].mapping;
                        break;
                    }
                }
            }
            const auto routes = mapping.value_or(SeverityMapping{});
            if (!valid_mapping(routes, fallback.size()))
                return {.error = RingError::invalid_configuration};
            const auto original = make_config(buffer_.size(), fallback, info.config_generation, routes);
            if (original.crc != info.config_crc)
                return {.error = RingError::invalid_configuration};
            configure(buffer_, fallback, original);
            result.configuration_restored = true;
        } else if (!valid[0] || !valid[1]) {
            const std::size_t good = valid[0] ? 0 : 1;
            const auto bad = 1 - good;
            const auto count = copies[good].count;
            const auto source = table(buffer_, count, good);

            store_bytes(table(buffer_, count, bad).data(), source.data(), source.size());
            store_bytes(config_bytes(buffer_, bad).data(), config_bytes(buffer_, good).data(), config_size);
            result.configuration_restored = true;
        }

        Config config;

        if (configuration(buffer_, config) != RingError::none)
            return {.error = RingError::configuration_lost};

        if (status == RingError::recovery_required) {
            publish(metadata_bytes(buffer_, stale), info);
            result.metadata_restored = true;
        }

        const auto first = watermark(buffer_, 0);
        const auto second = watermark(buffer_, 1);
        result.counter = std::max(first.value_or(0), second.value_or(0));

        // Preserve even a pending watermark before rebuilding any local states.
        for (std::size_t index = 0; index < config.count; ++index) {
            const auto memory = region(buffer_, config, index);

            if (memory.empty())
                return {.error = RingError::configuration_lost};

            const RingBuffer ring{memory};

            for (std::size_t copy = 0; copy < 2; ++copy)
                if (const auto state = ring.read_state(copy))
                    result.counter = std::max(result.counter, state->counter);
        }

        const auto restore = [&]() noexcept {
            for (std::size_t copy = 0; copy < 2; ++copy) {
                if (watermark(buffer_, copy) == result.counter)
                    continue;

                publish(state_bytes(buffer_, copy),
                        Global{Global::magic, result.counter, result.counter});
                result.state_reconstructed = true;
            }
        };

        // Keep a damaged pair unavailable for writes until physical recovery
        // has also found records whose local watermarks were lost.
        if (result.counter > std::max(first.value_or(0), second.value_or(0))) {
            const auto target = first.value_or(0) > second.value_or(0) ? 1u : 0u;

            publish(state_bytes(buffer_, target),
                    Global{Global::magic, result.counter, result.counter});
            result.state_reconstructed = true;
        }

        for (std::size_t index = 0; index < config.count; ++index) {
            RingBuffer ring{region(buffer_, config, index)};
            auto repaired = ring.repair();

            // Bounded by one CRC per possible start per pass (quadratic
            // worst case). Never erase a ring on budget exhaustion.
            if (repaired.error == RingError::recovery_failed)
                repaired = ring.repair_exhaustive();

            if (!repaired) {
                result.error = repaired.error;
                return result;
            }

            const auto state = ring.state();

            if (!state || state->pending()) {
                result.error = RingError::recovery_failed;
                return result;
            }

            ++result.buffers;
            if (index < details.size())
                details[index] = repaired;
            if (repaired.repaired)
                ++result.affected;
            result.recovered += repaired.recovered;
            result.discarded += repaired.discarded;
            result.discarded_known &= !repaired.state_lost;
            result.counter = std::max(result.counter, state->counter);
        }

        restore();
        result.error = validate();
        return result;
    }


} // namespace logweaver::impl
