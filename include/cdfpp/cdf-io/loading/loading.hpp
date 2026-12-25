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
#include "../common.hpp"
#include "../decompression.hpp"
#include "../desc-records.hpp"
#include "../endianness.hpp"
#include "./attribute.hpp"
#include "./buffers.hpp"
#include "./records-loading.hpp"
#include "./variable.hpp"
#include "cdfpp/cdf-enums.hpp"
#include "cdfpp/cdf-file.hpp"
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <numeric>
#include <optional>
#include <stdexcept>
#include <utility>

namespace cdf::io
{

namespace
{
    template <typename buffer_t>
    common::magic_numbers_t get_magic(buffer_t& buffer)
    {
        uint32_t magic[2];
        buffer.read(reinterpret_cast<char*>(magic), 0, sizeof(magic));
        endianness::decode_v<endianness::big_endian_t>(magic, 2);
        return { magic[0], magic[1] };
    }


    template <typename version_t, typename buffer_t>
    auto make_parsing_context(version_t, buffer_t&& buff, cdf_compression_type compression_type)
    {
        parsing_context_t<buffer_t, version_t> ctx { std::move(buff), compression_type };
        load_record(ctx.cdr, ctx.buffer, 8);
        load_record(ctx.gdr, ctx.buffer, ctx.cdr.GDRoffset);
        ctx.majority = common::majority(ctx.cdr);
        return ctx;
    }

    CDF from_repr(common::cdf_repr&& repr)
    {
        CDF cdf;
        cdf.majority = repr.majority;
        cdf.distribution_version = repr.distribution_version;
        cdf.attributes = std::move(repr.attributes);
        cdf.variables = std::move(repr.variables);
        cdf.lazy_loaded = repr.lazy;
        cdf.compression = repr.compression_type;
        cdf.compression_level = repr.compression_level;
        cdf.encoding = repr.encoding;
        cdf.checksum = repr.checksum;
        cdf.declared_variable_attributes = std::move(repr.declared_variable_attributes);
        cdf.leap_second_last_updated = repr.leap_second_last_updated;
        return cdf;
    }

    // Other checksum methods than MD5 are reserved, none is defined (CDR Flags bit 4).
    template <typename CDR_t>
    [[nodiscard]] cdf_checksum checksum_of(const CDR_t& cdr) noexcept
    {
        constexpr int32_t checksum_md5 = 4 | 8;
        return (cdr.Flags & checksum_md5) == checksum_md5 ? cdf_checksum::md5_checksum
                                                          : cdf_checksum::no_checksum;
    }

    // Each variable has a record of its own, so the file's size limits how many there can be.
    template <typename parsing_context_t>
    [[nodiscard]] std::size_t checked_variable_count(
        const parsing_context_t& parsing_context, int32_t count)
    {
        constexpr auto smallest_record
            = record_header_size<typename parsing_context_t::version_tag>;
        if (count < 0
            || static_cast<std::size_t>(count) > std::size(parsing_context.buffer) / smallest_record)
            throw_corrupt(parsing_context.cdr.GDRoffset,
                "declares " + std::to_string(count) + " variables");
        return static_cast<std::size_t>(count);
    }

    template <bool iso_8859_1_to_utf8, typename parsing_context_t>
    [[nodiscard]] std::optional<CDF> impl_parse_cdf(
        parsing_context_t& parsing_context, bool lazy_load = false)
    {
        common::cdf_repr repr { checked_variable_count(
                                    parsing_context, parsing_context.gdr.NrVars),
            checked_variable_count(parsing_context, parsing_context.gdr.NzVars) };
        repr.majority = parsing_context.majority;
        repr.distribution_version = parsing_context.distribution_version();
        repr.compression_type = parsing_context.compression_type;
        repr.compression_level = parsing_context.compression_level;
        repr.encoding = parsing_context.encoding();
        repr.checksum = checksum_of(parsing_context.cdr);
        repr.leap_second_last_updated = parsing_context.gdr.LeapSecondLastUpdated;
        repr.lazy = lazy_load;
        if (!attribute::load_all<typename parsing_context_t::version_tag, iso_8859_1_to_utf8>(
                parsing_context, repr))
            return std::nullopt;
        if (!variable::load_all<typename parsing_context_t::version_tag>(
                parsing_context, repr, lazy_load))
            return std::nullopt;
        return from_repr(std::move(repr));
    }

    template <typename cdf_version_tag_t, typename iso_8859_1_to_utf8, typename buffer_t>
    [[nodiscard]] std::optional<CDF> parse_cdf(
        buffer_t&& buffer, iso_8859_1_to_utf8, bool is_compressed = false, bool lazy_load = false)
    {
        if (is_compressed)
        {
            if (cdf_CCR_t<cdf_version_tag_t> CCR {}; load_record(CCR, buffer, 8))
            {
                cdf_CPR_t<cdf_version_tag_t> CPR;
                load_record(CPR, buffer, CCR.CPRoffset);
                auto parsing_ctx = make_parsing_context(cdf_version_tag_t {},
                    buffers::make_shared_array_adapter(decompressed_file(buffer, CCR, CPR.cType)),
                    CPR.cType);
                parsing_ctx.compression_level = gzip_level(CPR);
                return impl_parse_cdf<common::with_iso_8859_1_to_utf8<iso_8859_1_to_utf8>>(
                    parsing_ctx, lazy_load);
            }
            return std::nullopt;
        }
        else // Compression was introduced in CDF V2.6
        {
            auto parsing_ctx = make_parsing_context(cdf_version_tag_t {},
                std::forward<buffer_t>(buffer), cdf_compression_type::no_compression);
            if constexpr (!is_v3_v<cdf_version_tag_t>)
            {
                if (!has_v2_4_layout(parsing_ctx.cdr))
                {
                    auto new_ctx = make_parsing_context(v2_5_or_more_tag {},
                        std::move(parsing_ctx.buffer), cdf_compression_type::no_compression);
                    return impl_parse_cdf<common::with_iso_8859_1_to_utf8<iso_8859_1_to_utf8>>(
                        new_ctx, lazy_load);
                }
                else
                {
                    auto new_ctx = make_parsing_context(v2_4_or_less_tag {},
                        std::move(parsing_ctx.buffer), cdf_compression_type::no_compression);
                    return impl_parse_cdf<common::with_iso_8859_1_to_utf8<iso_8859_1_to_utf8>>(
                        new_ctx, lazy_load);
                }
            }
            else
            {
                return impl_parse_cdf<common::with_iso_8859_1_to_utf8<iso_8859_1_to_utf8>>(
                    parsing_ctx, lazy_load);
            }
        }
    }

    template <typename buffer_t, typename iso_8859_1_to_utf8>
    [[nodiscard]] auto _impl_load(
        buffer_t&& buffer, iso_8859_1_to_utf8 iso_8859_1_to_utf8_tag, bool lazy_load = false)
        -> decltype(buffer.read(std::declval<char*>(), 0UL, 0UL), std::optional<CDF> {})
    {
        if (std::size(buffer) < sizeof(common::magic_numbers_t))
            return std::nullopt;
        auto magic = get_magic(buffer);
        if (common::is_cdf(magic))
        {
            if (common::is_v3x(magic))
            {
                return parse_cdf<v3x_tag>(std::forward<buffer_t>(buffer), iso_8859_1_to_utf8_tag,
                    common::is_compressed(magic), lazy_load);
            }
            else
            {
                return parse_cdf<v2x_tag>(std::forward<buffer_t>(buffer), iso_8859_1_to_utf8_tag,
                    common::is_compressed(magic), lazy_load);
            }
        }
        return std::nullopt;
    }

    template <typename buffer_t>
    [[nodiscard]] auto impl_load(buffer_t&& buffer, bool iso_8859_1_to_utf8, bool lazy_load = false)
    {
        if (iso_8859_1_to_utf8)
            return _impl_load(
                std::forward<buffer_t>(buffer), common::iso_8859_1_to_utf8_t {}, lazy_load);
        else
            return _impl_load(
                std::forward<buffer_t>(buffer), common::no_iso_8859_1_to_utf8_t {}, lazy_load);
    }
} // namespace


[[nodiscard]] inline std::optional<CDF> load(
    const std::string& path, bool iso_8859_1_to_utf8 = true, bool lazy_load = true)
{
    if (std::filesystem::is_directory(path))
        throw std::runtime_error("Cannot load a directory as a CDF file: " + path);
    auto buffer = buffers::make_shared_file_adapter(path);
    if (buffer.is_valid())
    {
        return impl_load(std::move(buffer), iso_8859_1_to_utf8, lazy_load);
    }
    return std::nullopt;
}

#ifndef __EMSCRIPTEN__
// CDFpp's remote defaults, then the CDFPP_REMOTE_* variables. Reading ahead 1 MiB rather than
// cpp_utils' 256 KiB: CDF index records (VXRs) form linked lists, one round trip per link, and
// a wider window covers several links. On HelioCloud, loading every variable of a 53.6 MB MMS
// file took 30 round trips (10.5 s) instead of 142 (17-20 s), for about 1-2 MB more on small
// reads (docs/superpowers/specs/2026-11-02-remote-reads-design.md).
[[nodiscard]] inline cpp_utils::io::remote_buffer_options default_remote_options()
{
    return cpp_utils::io::remote_buffer_options::from_env(
        "CDFPP_REMOTE_", { .read_ahead = 1024 * 1024 });
}

// Loads from a range_reader (a remote object, S3...): only the bytes parsing needs are fetched,
// in batches, each at most once. Options left unset come from CDFPP_REMOTE_* variables.
template <cpp_utils::io::range_reader reader_t>
[[nodiscard]] inline std::optional<CDF> load(reader_t reader, bool iso_8859_1_to_utf8 = true,
    bool lazy_load = true,
    cpp_utils::io::remote_buffer_options options = default_remote_options())
{
    const auto size = reader.size();
    if (size < sizeof(common::magic_numbers_t))
        return std::nullopt;
    return impl_load(
        buffers::make_shared_remote_adapter(std::move(reader), size, std::move(options)),
        iso_8859_1_to_utf8, lazy_load);
}
#endif

// A string literal is a path. Without this overload, load("file.cdf", true, false) would bind
// to load(const char* data, std::size_t size, ...) with size == 1.
template <std::size_t N>
[[nodiscard]] inline std::optional<CDF> load(
    const char (&path)[N], bool iso_8859_1_to_utf8 = true, bool lazy_load = true)
{
    return load(std::string { path }, iso_8859_1_to_utf8, lazy_load);
}

[[nodiscard]] inline std::optional<CDF> load(
    const std::vector<char>& data, bool iso_8859_1_to_utf8 = true, bool lazy_load = false)
{
    if (std::size(data))
    {
        return impl_load(buffers::make_shared_array_adapter(data), iso_8859_1_to_utf8, lazy_load);
    }
    return std::nullopt;
}

[[nodiscard]] inline std::optional<CDF> load(
    std::vector<char>&& data, bool iso_8859_1_to_utf8 = true, bool lazy_load = true)
{
    if (std::size(data))
    {
        return impl_load(
            buffers::make_shared_array_adapter(std::move(data)), iso_8859_1_to_utf8, lazy_load);
    }
    return std::nullopt;
}

[[nodiscard]] inline std::optional<CDF> load(
    const char* data, std::size_t size, bool iso_8859_1_to_utf8 = true, bool lazy_load = false)
{
    if (size != 0 && data != nullptr)
    {
        return impl_load(
            buffers::make_shared_array_adapter(data, size), iso_8859_1_to_utf8, lazy_load);
    }
    return std::nullopt;
}
}
