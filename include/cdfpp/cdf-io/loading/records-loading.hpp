/*------------------------------------------------------------------------------
-- The MIT License (MIT)
--
-- Copyright © 2024, Laboratory of Plasma Physics- CNRS
--
-- Permission is hereby granted, free of charge, to any person obtaining a copy
-- of this software and associated documentation files (the “Software”), to deal
-- in the Software without restriction, including without limitation the rights
-- to use, copy, modify, merge, publish, distribute, sublicense, and/or sell copies
-- of the Software, and to permit persons to whom the Software is furnished to do
-- so, subject to the following conditions:
--
-- The above copyright notice and this permission notice shall be included in all
-- copies or substantial portions of the Software.
--
-- THE SOFTWARE IS PROVIDED “AS IS”, WITHOUT WARRANTY OF ANY KIND, EXPRESS OR IMPLIED,
-- INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY, FITNESS FOR A
-- PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT
-- HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION
-- OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION WITH THE
-- SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.
-------------------------------------------------------------------------------*/
/*-- Author : Alexis Jeandet
-- Mail : alexis.jeandet@member.fsf.org
----------------------------------------------------------------------------*/
#pragma once

#include "../desc-records.hpp"
#include "../endianness.hpp"
#include "../decompression.hpp"
#include "./buffers.hpp"
#include "cdfpp/cdf-helpers.hpp"
#include <cpp_utils/serde/serde.hpp>
#include <algorithm>
#include <functional>
#include <limits>
#include <span>
#include <stdexcept>
#include <string>
#include <utility>
#include <variant>
namespace cdf::io
{

// Readers don't need the level to decompress, so an out of range one is replaced, not an error.
template <typename cpr_t>
[[nodiscard]] int32_t gzip_level(const cpr_t& cpr)
{
    if (cpr.cType == cdf_compression_type::gzip_compression && std::size(cpr.cParms) >= 1
        && cpr.cParms[0] >= 1 && cpr.cParms[0] <= 9)
        return cpr.cParms[0];
    return default_gzip_level;
}

// Before version 2.5, the CDR had a longer copyright and each VDR 128 unused bytes. NASA's library
// removes both when it updates such a file, which can keep its old version number.
template <typename cdr_t>
[[nodiscard]] bool has_v2_4_layout(const cdr_t& cdr)
{
    constexpr std::size_t shortened_CDR_size = 304;
    return cdr.Release < 5 && cdr.header.record_size > shortened_CDR_size;
}

template <typename buffer_t, typename version_t>
struct parsing_context_t
{
    inline static constexpr bool v3 = is_v3_v<version_t>;
    using version_tag = version_t;
    buffer_t buffer;
    cdf_CDR_t<version_t> cdr;
    cdf_GDR_t<version_t> gdr;
    cdf_majority majority;
    cdf_compression_type compression_type;
    int32_t compression_level = default_gzip_level;

    parsing_context_t(buffer_t&& buff, cdf_compression_type compression_type)
            : buffer { std::move(buff) }, cdr {}, gdr {}, compression_type { compression_type }
    {
    }
    inline cdf_encoding encoding() { return cdr.Encoding; }
    inline std::tuple<int32_t, int32_t, int32_t> distribution_version()
    {
        return { cdr.Version, cdr.Release, cdr.Increment };
    }
};

[[noreturn]] inline void throw_corrupt(std::size_t offset, const std::string& reason)
{
    throw std::runtime_error { "corrupt CDF: record at offset " + std::to_string(offset) + " "
        + reason };
}

template <typename version_t, typename buffer_t>
std::size_t record_size_at(const buffer_t& buffer, std::size_t offset)
{
    const std::uint64_t size = endianness::decode<endianness::big_endian_t,
        cdf_offset_field_t<version_t>>(buffer.data() + offset);
    // On 32-bit platforms, a size too big for them must not become a small one.
    return static_cast<std::size_t>(
        std::min<std::uint64_t>(size, std::numeric_limits<std::size_t>::max()));
}

template <typename version_t>
inline constexpr std::size_t record_header_size
    = sizeof(cdf_offset_field_t<version_t>) + sizeof(cdf_record_type);

// Checks that the file holds these bytes, and fetches them when the buffer is remote.
template <typename buffer_t>
void ensure_bytes(const buffer_t& buffer, std::size_t offset, std::size_t size)
{
    if constexpr (requires { buffer.ensure(offset, size); })
        buffer.ensure(offset, size);
    else if (offset > std::size(buffer) || size > std::size(buffer) - offset)
        throw_corrupt(offset, "goes past the end of the file");
}

// First the header, which gives the record's size, then the whole record.
template <typename version_t, typename buffer_t>
[[nodiscard]] std::size_t ensure_versioned_record(
    const buffer_t& buffer, std::size_t offset, bool header_only)
{
    ensure_bytes(buffer, offset, record_header_size<version_t>);
    if (header_only)
        return record_header_size<version_t>;
    const auto size = record_size_at<version_t>(buffer, offset);
    if (size < record_header_size<version_t>)
        throw_corrupt(
            offset, "is smaller than its own header (" + std::to_string(size) + " bytes)");
    ensure_bytes(buffer, offset, size);
    return size;
}

// The bytes a record is decoded from, checked to be in the file and fetched. Decoding only sees
// the record itself: a damaged count can't make it read what follows.
template <typename record_t, typename buffer_t>
std::span<const char> ensure_record(const buffer_t& buffer, std::size_t offset)
{
    using plain_record_t = std::remove_cvref_t<record_t>;
    if constexpr (requires { typename plain_record_t::cdf_version_t; })
    {
        const auto size = ensure_versioned_record<typename plain_record_t::cdf_version_t>(
            buffer, offset, is_cdf_DR_header_v<record_t>);
        return { buffer.data() + offset, size };
    }
    else
    {
        const std::size_t available = std::size(buffer) - std::min(offset, std::size(buffer));
        if constexpr (requires { buffer.ensure(offset, available); })
            buffer.ensure(offset, std::min(sizeof(plain_record_t), available));
        return { buffer.data() + std::size(buffer) - available, available };
    }
}

// Called with a raw buffer/stream directly: records with no external-context need
// (CDR/GDR/CCR/CPR at file scope), or the unit tests exercising a buffer container directly.
//
// The explicit cpp_utils::serde::no_context{} is load-bearing, not decorative:
// cpp_utils::serde::deserialize's mutating (SPLIT_FIELDS-generated) overload has no
// default for its context parameter — unlike the value-returning convenience
// overload — so omitting it doesn't fall back to no_context, it silently shifts
// every field binding by one position (the first decomposed field gets bound to the
// context slot instead of being read at all). Confirmed by a standalone repro
// against the real cpp_utils headers before writing this comment.
template <typename record_t, typename buffer_t>
inline std::size_t load_record(record_t& r, buffer_t&& buffer, std::size_t offset)
{
    const auto bytes = ensure_record<record_t>(buffer, offset);
    return offset + cpp_utils::serde::deserialize(r, bytes, 0, cpp_utils::serde::no_context {});
}

// Called with the full parsing_context_t (as begin_ADR/begin_VDR/etc. do) for a
// record type that needs no external context — unwrap to the byte buffer.
template <typename record_t, typename buffer_t, typename version_t>
inline std::size_t load_record(
    record_t& r, parsing_context_t<buffer_t, version_t>& parsing_context, std::size_t offset)
{
    return load_record(r, parsing_context.buffer, offset);
}

// DimVarys needs the GDR's rNumDims, external to the record itself.
template <typename version_t, typename buffer_t>
inline std::size_t load_record(cdf_rVDR_t<version_t>& r, const buffer_t& buffer,
    std::size_t offset, const vdr_context_t<version_t>& vdr_context)
{
    const auto bytes = ensure_record<cdf_rVDR_t<version_t>>(buffer, offset);
    return offset + cpp_utils::serde::deserialize(r, bytes, 0, vdr_context);
}

template <typename version_t, typename buffer_t>
inline std::size_t load_record(cdf_rVDR_t<version_t>& r,
    parsing_context_t<buffer_t, version_t>& parsing_context, std::size_t offset)
{
    return load_record(r, parsing_context.buffer, offset,
        vdr_context_t<version_t> { parsing_context.gdr.rNumDims });
}

// Records are linked by their offsets, and a damaged file can link them in a loop. Finds one
// with a single comparison per record and no memory:
// https://en.wikipedia.org/wiki/Cycle_detection#Brent's_algorithm
struct loop_detector
{
    std::size_t seen = 0;
    std::size_t steps = 0;
    std::size_t limit = 1;

    void visit(std::size_t offset)
    {
        if (offset == seen)
            throw_corrupt(offset, "is linked in a loop");
        if (++steps == limit)
        {
            seen = offset;
            steps = 0;
            limit *= 2;
        }
    }
};

// The whole file a CCR holds, with the magic numbers before it: the offsets it uses count them.
template <typename buffer_t, typename version_t>
[[nodiscard]] no_init_vector<char> decompressed_file(
    const buffer_t& buffer, const cdf_CCR_t<version_t>& ccr, cdf_compression_type compression_type)
{
    constexpr std::size_t magic_size = 8;
    if (ccr.uSize > decompression::max_inflated_size(compression_type, std::size(ccr.data))
        || ccr.uSize > static_cast<std::size_t>(std::numeric_limits<std::ptrdiff_t>::max())
                - magic_size)
        throw_corrupt(magic_size,
            "can't hold the " + std::to_string(ccr.uSize) + " bytes it declares");
    no_init_vector<char> data(magic_size + static_cast<std::size_t>(ccr.uSize));
    buffer.read(data.data(), 0, magic_size);
    if (decompression::inflate(
            compression_type, ccr.data, data.data() + magic_size, std::size(data) - magic_size)
        != ccr.uSize)
        throw_corrupt(magic_size, "can't be decompressed");
    return data;
}

template <typename version_t>
struct cdf_mutable_variable_record_t
{
    inline static constexpr bool v3 = is_v3_v<version_t>;
    using vvr_t = cdf_VVR_t<version_t>;
    using cvvr_t = cdf_CVVR_t<version_t>;
    using vxr_t = cdf_VXR_t<version_t>;

    std::variant<std::monostate, vvr_t, cvvr_t, vxr_t> actual_record;

    cdf_DR_header<version_t, cdf_record_type::UIR> header;

    template <typename... Ts>
    auto visit(Ts... lambdas) const
    {
        return std::visit(helpers::Visitor { lambdas... }, actual_record);
    }
};

template <typename T, typename U>
std::size_t load_mut_record(
    cdf_mutable_variable_record_t<T>& s, const U& parsing_context, std::size_t offset)
{
    using mutable_record = cdf_mutable_variable_record_t<T>;
    using enum cdf_record_type;
    load_record(s.header, parsing_context, offset);
    switch (s.header.record_type)
    {
        case CVVR:
            s.actual_record.template emplace<typename mutable_record::cvvr_t>();
            return load_record(std::get<typename mutable_record::cvvr_t>(s.actual_record),
                parsing_context, offset);
        case VVR:
            s.actual_record.template emplace<typename mutable_record::vvr_t>();
            return load_record(
                std::get<typename mutable_record::vvr_t>(s.actual_record), parsing_context, offset);
        case VXR:
            s.actual_record.template emplace<typename mutable_record::vxr_t>();
            return load_record(
                std::get<typename mutable_record::vxr_t>(s.actual_record), parsing_context, offset);
        default:
            return 0;
    }
}

template <typename value_t, typename parsing_context_t, typename... Args>
struct blk_iterator
{
    using iterator_category = std::forward_iterator_tag;
    using value_type = std::pair<std::size_t, value_t>;
    using difference_type = std::ptrdiff_t;
    using pointer = void;
    using reference = value_type&;

    std::size_t offset;
    value_type block;
    parsing_context_t& parsing_context;
    std::function<std::size_t(value_t&)> next;
    std::tuple<Args...> load_opt_args;
    loop_detector loops;

    blk_iterator(std::size_t offset, parsing_context_t& parsing_context,
        std::function<std::size_t(value_t&)>&& next, Args... args)
            : offset { offset }
            , block {}
            , parsing_context { parsing_context }
            , next { std::move(next) }
            , load_opt_args { args... }
    {
        if (offset != 0)
            wrapper_load(offset, std::make_index_sequence<sizeof...(Args)> {});
    }

    bool operator==(const blk_iterator& other) const { return other.offset == offset; }

    blk_iterator& operator+(int n)
    {
        step_forward(n);
        return *this;
    }

    blk_iterator& operator+=(int n)
    {
        step_forward(n);
        return *this;
    }

    blk_iterator& operator++(int)
    {
        step_forward();
        return *this;
    }

    blk_iterator& operator++()
    {
        step_forward();
        return *this;
    }

    template <size_t... Is>
    std::size_t wrapper_load(std::size_t offset, std::index_sequence<Is...>)
    {
        loops.visit(offset);
        block.first = offset;
        return load_record(block.second, parsing_context, offset, std::get<Is>(load_opt_args)...);
    }

    void step_forward(int n = 1)
    {
        while (n > 0)
        {
            n--;
            offset = next(block.second);
            if (offset != 0)
            {
                wrapper_load(offset, std::make_index_sequence<sizeof...(Args)> {});
            }
        }
    }

    const value_type* operator->() const { return &block; }
    const value_type& operator*() const { return block; }
    value_type* operator->() { return &block; }
    value_type& operator*() { return block; }
};

template <typename parsing_context_t>
auto begin_ADR(parsing_context_t& parsing_context)
{
    using adr_t = cdf_ADR_t<typename parsing_context_t::version_tag>;
    return blk_iterator<adr_t, parsing_context_t> { static_cast<std::size_t>(
                                                        parsing_context.gdr.ADRhead),
        parsing_context, [](const adr_t& adr) { return adr.ADRnext; } };
}

template <typename parsing_context_t>
auto end_ADR(parsing_context_t& parsing_context)
{
    using adr_t = cdf_ADR_t<typename parsing_context_t::version_tag>;
    return blk_iterator<adr_t, parsing_context_t> { 0, parsing_context,
        [](const auto& adr) -> decltype(adr.ADRnext) { return 0; } };
}

template <typename version_t, typename buffer_t>
auto begin_AgrEDR(const cdf_ADR_t<version_t>& adr, buffer_t& buffer)
{
    using aedr_t = cdf_AgrEDR_t<version_t>;

    return blk_iterator<aedr_t, buffer_t> { static_cast<std::size_t>(adr.AgrEDRhead), buffer,
        [](const aedr_t& aedr) { return aedr.AEDRnext; } };
}

template <typename version_t, typename buffer_t>
auto end_AgrEDR(const cdf_ADR_t<version_t>&, buffer_t& buffer)
{
    return blk_iterator<cdf_AgrEDR_t<version_t>, buffer_t> { 0, buffer,
        [](const auto& aedr) -> decltype(aedr.AEDRnext) { return 0; } };
}

template <typename version_t, typename buffer_t>
auto begin_AzEDR(const cdf_ADR_t<version_t>& adr, buffer_t& buffer)
{
    using aedr_t = cdf_AzEDR_t<version_t>;

    return blk_iterator<aedr_t, buffer_t> { static_cast<std::size_t>(adr.AzEDRhead), buffer,
        [](const aedr_t& aedr) { return aedr.AEDRnext; } };
}


template <typename version_t, typename buffer_t>
auto end_AzEDR(const cdf_ADR_t<version_t>&, buffer_t& buffer)
{
    return blk_iterator<cdf_AzEDR_t<version_t>, buffer_t> { 0, buffer,
        [](const auto& aedr) -> decltype(aedr.AEDRnext) { return 0; } };
}

template <cdf_r_z type, typename version_t, typename buffer_t>
auto begin_AEDR(const cdf_ADR_t<version_t>& adr, buffer_t& buffer)
{
    if constexpr (type == cdf_r_z::r)
        return begin_AgrEDR(adr, buffer);
    else
        return begin_AzEDR(adr, buffer);
}


template <cdf_r_z type, typename version_t, typename buffer_t>
auto end_AEDR(const cdf_ADR_t<version_t>& adr, buffer_t& buffer)
{
    if constexpr (type == cdf_r_z::r)
        return end_AgrEDR(adr, buffer);
    else
        return end_AzEDR(adr, buffer);
}


template <cdf_r_z type, typename parsing_context_t>
auto begin_VDR(parsing_context_t& parsing_context)
{
    using version_t = typename parsing_context_t::version_tag;
    if constexpr (type == cdf_r_z::r)
    {
        using vdr_t = cdf_rVDR_t<version_t>;
        return blk_iterator<vdr_t, parsing_context_t> { static_cast<std::size_t>(
                                                            parsing_context.gdr.rVDRhead),
            parsing_context, [](const vdr_t& vdr) { return vdr.VDRnext; } };
    }
    else if constexpr (type == cdf_r_z::z)
    {
        using vdr_t = cdf_zVDR_t<version_t>;
        return blk_iterator<vdr_t, parsing_context_t> { static_cast<std::size_t>(
                                                            parsing_context.gdr.zVDRhead),
            parsing_context, [](const vdr_t& vdr) { return vdr.VDRnext; } };
    }
}

template <cdf_r_z type, typename parsing_context_t>
auto end_VDR(parsing_context_t& parsing_context)
{
    using version_t = typename parsing_context_t::version_tag;
    if constexpr (type == cdf_r_z::r)
    {
        using vdr_t = cdf_rVDR_t<version_t>;
        return blk_iterator<vdr_t, parsing_context_t> { 0, parsing_context,
            [](const auto& vdr) -> decltype(vdr.VDRnext) { return 0; } };
    }
    else if constexpr (type == cdf_r_z::z)
    {
        using vdr_t = cdf_zVDR_t<version_t>;
        return blk_iterator<vdr_t, parsing_context_t> { 0, parsing_context,
            [](const auto& vdr) -> decltype(vdr.VDRnext) { return 0; } };
    }
}

template <typename vdr_t, typename version_t, typename buffer_t>
auto begin_VXR(const vdr_t& vdr, buffer_t& buffer)
{
    using vxr_t = cdf_VXR_t<version_t>;
    return blk_iterator<vxr_t, buffer_t> { vdr.VXRhead, buffer,
        [](const vxr_t& vxr) { return vxr.VXRnext; } };
}

template <typename vdr_t, typename version_t, typename buffer_t>
auto end_VXR(const vdr_t&, buffer_t& buffer)
{
    return blk_iterator<cdf_VXR_t<version_t>, buffer_t> { 0, buffer,
        []([[maybe_unused]] const auto& vxr) { return 0; } };
}

} // namespace cdf::io
