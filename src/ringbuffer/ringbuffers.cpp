#include "ringbuffers.hpp"

#include <algorithm>
#include <array>
#include <limits>


namespace logweaver::impl {

    namespace {

        using Sizes = RingBuffers::Sizes;

        struct Config {
            std::uint64_t signature{};
            std::uint64_t total{};
            std::uint64_t count{};
            std::uint32_t table_crc{};
            std::uint32_t crc{};

            using Layout = HeaderLayout<
                Config, &Config::signature, &Config::total, &Config::count,
                &Config::table_crc, &Config::crc
            >;

            bool operator==(const Config&) const = default;
        };


        struct Descriptor {
            offset_t offset{};
            std::uint64_t size{};
            std::uint32_t crc{};

            using Layout = HeaderLayout<
                Descriptor, &Descriptor::offset, &Descriptor::size, &Descriptor::crc
            >;

            bool operator==(const Descriptor&) const = default;
        };


        struct Global {
            std::uint64_t signature{};
            std::uint64_t generation{};
            counter_t counter{};
            std::uint32_t crc{};

            using Layout = HeaderLayout<
                Global, &Global::signature, &Global::generation,
                &Global::counter, &Global::crc
            >;
        };


        constexpr std::uint64_t config_signature = 0x015445535657474CULL;
        constexpr std::uint64_t state_signature = 0x01544E435657474CULL;
        constexpr auto config_size = Config::Layout::size;
        constexpr auto state_size = Global::Layout::size;
        constexpr auto descriptor_size = Descriptor::Layout::size;
        constexpr auto states_offset = 2 * config_size;
        constexpr auto tables_offset = states_offset + 2 * state_size;
        constexpr auto maximum = std::numeric_limits<counter_t>::max();


        template<class Header>
        void publish(MutableBlob bytes, const Header& header) noexcept
        {
            constexpr auto length = Header::Layout::size;
            constexpr auto end = Header::Layout::template offset<&Header::crc>();
            std::array<std::byte, length> encoded{};

            write_header(encoded, header);
            write_at(encoded, end, crc32(Blob{encoded}.first(end)));
            store_bytes(bytes.data(), encoded.data(), length);
        }


        template<class Header>
        bool decode(Blob bytes, Header& header) noexcept
        {
            constexpr auto end = Header::Layout::template offset<&Header::crc>();

            read_header(bytes, header);
            return header.crc == crc32(bytes.first(end));
        }


        bool fits(std::size_t size, std::uint64_t count) noexcept
        {
            return count && size >= tables_offset &&
                   count <= (size - tables_offset) /
                       (2 * descriptor_size + RingBuffer::minimum_size);
        }


        std::size_t data_offset(std::size_t count) noexcept
        {
            return tables_offset + 2 * count * descriptor_size;
        }


        MutableBlob table(
            MutableBlob memory,
            std::size_t count,
            std::size_t copy
        ) noexcept
        {
            const auto length = count * descriptor_size;

            return memory.subspan(tables_offset + copy * length, length);
        }


        RingError read_config(
            Blob memory,
            std::size_t copy,
            Config& config
        ) noexcept
        {
            if (memory.size() < tables_offset)
                return RingError::buffer_too_small;

            if (!decode(memory.subspan(copy * config_size), config))
                return RingError::configuration_lost;

            if (config.signature != config_signature) {
                if ((config.signature << 8) == (config_signature << 8))
                    return RingError::unsupported_version;

                return RingError::configuration_lost;
            }

            if (config.total != memory.size() || !fits(memory.size(), config.count))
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
                    item.size > memory.size() - offset)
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
                first.offset > memory.size() || first.size < RingBuffer::minimum_size ||
                first.size > memory.size() - first.offset)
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


        bool matches(const Config& config, Sizes sizes) noexcept
        {
            if (config.count != sizes.size())
                return false;

            Crc32 crc;
            auto offset = data_offset(sizes.size());

            for (auto size : sizes) {
                std::array<std::byte, descriptor_size> bytes{};
                publish(bytes, Descriptor{offset, size});
                crc.append(Blob{bytes}.first(descriptor_fields));
                offset += size;
            }

            return crc.value() == config.table_crc;
        }


        void configure(MutableBlob memory, Sizes sizes) noexcept
        {
            for (std::size_t copy = 0; copy < 2; ++copy) {
                auto bytes = table(memory, sizes.size(), copy);
                auto offset = data_offset(sizes.size());

                for (std::size_t index = 0; index < sizes.size(); ++index) {
                    publish(bytes.subspan(index * descriptor_size),
                            Descriptor{offset, sizes[index]});
                    offset += sizes[index];
                }

                publish(memory.subspan(copy * config_size),
                        Config{config_signature, memory.size(), sizes.size(), table_checksum(bytes)});
            }
        }


        std::optional<counter_t> watermark(Blob memory, std::size_t copy) noexcept
        {
            Global state;

            if (memory.size() < tables_offset ||
                !decode(memory.subspan(states_offset + copy * state_size), state) ||
                state.signature != state_signature || state.generation != state.counter)
                return std::nullopt;

            return state.counter;
        }


        MutableBlob states(MutableBlob memory) noexcept
        {
            return memory.subspan(states_offset, 2 * state_size);
        }

    } // namespace


    std::optional<std::size_t> RingBuffers::required_size(Sizes sizes) noexcept
    {
        constexpr auto limit = std::min<std::uintmax_t>(
            maximum, std::numeric_limits<std::size_t>::max()
        );

        if (!fits(limit, sizes.size()))
            return std::nullopt;

        auto total = data_offset(sizes.size());

        for (auto size : sizes) {
            if (size < RingBuffer::minimum_size || size > limit - total)
                return std::nullopt;

            total += size;
        }

        return total;
    }


    RingError RingBuffers::initialize(Sizes sizes) noexcept
    {
        const auto required = required_size(sizes);

        if (!required || overlaps(buffer_, std::as_bytes(sizes)))
            return RingError::invalid_configuration;

        if (*required > buffer_.size())
            return RingError::buffer_too_small;

        configure(buffer_, sizes);
        reserve(states(buffer_), 0);

        auto offset = data_offset(sizes.size());

        for (auto size : sizes) {
            RingBuffer ring{buffer_.subspan(offset, size)};
            const auto error = ring.initialize();

            if (error != RingError::none)
                return error;

            offset += size;
        }

        return RingError::none;
    }


    std::optional<std::size_t> RingBuffers::size() const noexcept
    {
        Config config;

        if (configuration(buffer_, config) != RingError::none)
            return std::nullopt;

        return config.count;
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
        const Global state{state_signature, counter, counter};

        publish(bytes, state);
        publish(bytes.subspan(state_size), state);
    }


    WriteResult RingBuffers::write(
        std::size_t index,
        const LogEntry& entry
    ) noexcept
    {
        Config config;
        const auto error = configuration(buffer_, config);

        if (error != RingError::none)
            return {.error = error};

        if (index >= config.count)
            return {.error = RingError::invalid_index};

        const auto memory = region(buffer_, config, index);
        const auto current = counter();

        if (!current || memory.empty())
            return {.error = RingError::recovery_required};

        if (*current == maximum)
            return {.error = RingError::counter_overflow};

        for (auto field : entry.fields())
            if (overlaps(states(buffer_), field))
                return {.error = RingError::overlapping_source};

        return RingBuffer{memory}.write_impl(entry, *current + 1, states(buffer_));
    }


    RingCursor RingBuffers::forward(Workspace workspace, counter_t after) const noexcept
    {
        return cursor(workspace, std::nullopt, false, after);
    }


    RingCursor RingBuffers::forward(
        Workspace workspace,
        Selection indices,
        counter_t after
    ) const noexcept
    {
        return cursor(workspace, indices, false, after);
    }


    RingCursor RingBuffers::reverse(Workspace workspace) const noexcept
    {
        return cursor(workspace, std::nullopt, true, 0);
    }


    RingCursor RingBuffers::reverse(Workspace workspace, Selection indices) const noexcept
    {
        return cursor(workspace, indices, true, 0);
    }


    RingCursor RingBuffers::cursor(
        Workspace workspace,
        std::optional<Selection> indices,
        bool reverse,
        counter_t after
    ) const noexcept
    {
        RingCursor result;
        Config config;
        result.error_ = configuration(buffer_, config);

        if (result.error_ != RingError::none)
            return result;

        const auto limit = counter();
        const auto count = indices ? indices->size() : config.count;

        if (!limit)
            result.error_ = RingError::invalid_state;
        else if (count > workspace.size())
            result.error_ = RingError::insufficient_workspace;
        else if (overlaps(buffer_, std::as_bytes(workspace)) ||
                 (indices && overlaps(std::as_bytes(*indices), std::as_bytes(workspace))))
            result.error_ = RingError::overlapping_source;

        if (result.error_ != RingError::none)
            return result;

        result.limit_ = *limit;
        result.reverse_ = reverse;
        result.slots_ = workspace.first(count);

        for (std::size_t slot_index = 0; slot_index < count; ++slot_index) {
            const auto index = indices ? (*indices)[slot_index] : slot_index;
            auto& slot = workspace[slot_index];

            if (index >= config.count) {
                result.error_ = RingError::invalid_index;
                return result;
            }

            slot.memory_ = region(buffer_, config, index);
            const RingBuffer ring{slot.memory_};
            const auto state = ring.state();

            if (!state || state->pending() || state->counter > *limit) {
                result.error_ = RingError::invalid_state;
                return result;
            }

            slot.state_ = *state;
            slot.remaining_ = state->count;

            if (state->empty())
                continue;

            const auto position = reverse ? ring.last() : ring.first();

            if (!position ||
                (reverse ? position->record.header.next != state->first
                         : position->record.header.prev != state->last)) {
                result.error_ = RingError::corrupted_link;
                return result;
            }

            slot.candidate_ = {index, *position};

            while (!reverse && slot.remaining_ &&
                   slot.candidate_.position.record.header.counter <= after) {
                result.advance(slot);

                if (result.error_ != RingError::none)
                    return result;
            }
        }

        return result;
    }


    void RingCursor::advance(Slot& slot) noexcept
    {
        auto& position = slot.candidate_.position;
        const auto& header = position.record.header;
        const auto& state = slot.state_;

        if (!header.counter || header.counter > state.counter) {
            error_ = RingError::corrupted_record;
            return;
        }

        if (--slot.remaining_ == 0) {
            if (position.offset != (reverse_ ? state.first : state.last) ||
                (reverse_ ? header.prev != state.last : header.next != state.first))
                error_ = RingError::corrupted_link;

            return;
        }

        const RingBuffer ring{slot.memory_};
        const auto following = reverse_ ? ring.prev(position) : ring.next(position);

        if (!following ||
            (reverse_ ? following->record.header.counter >= header.counter
                      : following->record.header.counter <= header.counter)) {
            error_ = RingError::corrupted_link;
            return;
        }

        position = *following;
    }


    std::optional<MergedRecord> RingCursor::next() noexcept
    {
        if (error_ != RingError::none)
            return std::nullopt;

        Slot* selected{};
        counter_t best{};

        for (auto& slot : slots_) {
            if (!slot.remaining_)
                continue;

            const auto value = slot.candidate_.position.record.header.counter;

            if (selected && value == best) {
                error_ = RingError::duplicate_counter;
                return std::nullopt;
            }

            if (!selected || (reverse_ ? value > best : value < best)) {
                selected = &slot;
                best = value;
            }
        }

        if (!selected)
            return std::nullopt;

        if (!best || best > limit_ ||
            (previous_ && (reverse_ ? best >= *previous_ : best <= *previous_))) {
            error_ = RingError::corrupted_record;
            return std::nullopt;
        }

        const auto result = selected->candidate_;
        previous_ = best;
        advance(*selected);

        if (error_ != RingError::none)
            return std::nullopt;

        return result;
    }


    RingError RingBuffers::validate() const noexcept
    {
        Config config;
        const auto error = configuration(buffer_, config);

        if (error != RingError::none)
            return error;

        if (!valid_table(buffer_, config, 0) || !valid_table(buffer_, config, 1))
            return RingError::configuration_lost;

        const auto global = counter();

        if (!global)
            return RingError::invalid_state;

        for (std::size_t index = 0; index < config.count; ++index) {
            const RingBuffer ring{region(buffer_, config, index)};
            const auto status = ring.validate();

            if (status != RingError::none)
                return status;

            const auto first = ring.read_state(0);
            const auto second = ring.read_state(1);

            if (!first || !second || first->counter < second->counter ||
                first->counter > *global)
                return RingError::invalid_state;

            // Pairwise merges detect duplicates without allocating K slots.
            if (!first->count)
                continue;

            for (std::size_t other = 0; other < index; ++other) {
                std::array<RingCursor::Slot, 2> slots{};
                const std::array indices{other, index};
                auto merged = forward(slots, indices);

                while (merged.next()) {}

                if (merged.error() != RingError::none)
                    return merged.error();
            }
        }

        return RingError::none;
    }


    CollectionRepair RingBuffers::repair(Sizes fallback) noexcept
    {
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

        if (!valid[0] && !valid[1]) {
            if (fallback.empty())
                return {.error = RingError::configuration_lost};

            const auto required = required_size(fallback);

            if (!required || *required > buffer_.size() ||
                overlaps(buffer_, std::as_bytes(fallback)))
                return {.error = RingError::invalid_configuration};

            for (std::size_t copy = 0; copy < 2; ++copy) {
                Config surviving;

                if (read_config(buffer_, copy, surviving) == RingError::none &&
                    !matches(surviving, fallback))
                    return {.error = RingError::invalid_configuration};
            }

            configure(buffer_, fallback);
            result.configuration_restored = true;
        } else if (!valid[0] || !valid[1]) {
            const std::size_t good = valid[0] ? 0 : 1;
            const auto bad = 1 - good;
            const auto count = copies[good].count;
            const auto source = table(buffer_, count, good);

            store_bytes(table(buffer_, count, bad).data(), source.data(), source.size());
            store_bytes(buffer_.data() + bad * config_size,
                        buffer_.data() + good * config_size, config_size);
            result.configuration_restored = true;
        }

        Config config;

        if (configuration(buffer_, config) != RingError::none)
            return {.error = RingError::configuration_lost};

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

                publish(states(buffer_).subspan(copy * state_size),
                        Global{state_signature, result.counter, result.counter});
                result.state_reconstructed = true;
            }
        };

        // Keep a damaged pair unavailable for writes until physical recovery
        // has also found records whose local watermarks were lost.
        if (result.counter > std::max(first.value_or(0), second.value_or(0))) {
            const auto target = first.value_or(0) > second.value_or(0) ? 1u : 0u;

            publish(states(buffer_).subspan(target * state_size),
                    Global{state_signature, result.counter, result.counter});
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

            const auto pending = ring.read_state(1);

            if (!pending || pending->counter > state->counter) {
                auto backup = *state;
                if (!state->generation)
                    return {.error = RingError::invalid_state};

                backup.generation = state->generation - 1;
                ring.write_state(backup);
            }

            ++result.buffers;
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
