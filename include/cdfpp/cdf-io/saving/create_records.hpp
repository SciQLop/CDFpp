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

#include "../compression.hpp"
#include "../desc-records.hpp"
#include "./records-saving.hpp"
#include "./utf8-text.hpp"
#include "cdfpp/cdf-enums.hpp"
#include "cdfpp/cdf-file.hpp"
#include "cdfpp/cdf-parallel.hpp"
#include <cpp_utils/containers/no_init_vector.hpp>
using cpp_utils::containers::no_init_vector;
#include <algorithm>
#include <cstring>
#include <fstream>
#include <iostream>
#include <numeric>
#include <optional>
#include <string_view>
#include <utility>

namespace cdf::io
{

namespace saving
{

    inline record_wrapper<cdf_CPR_t<v3x_tag>> make_cpr(cdf_compression_type ct, int32_t gzip_level)
    {
        record_wrapper<cdf_CPR_t<v3x_tag>> cpr { { {}, ct, 0, 0, {} } };
        switch (ct)
        {
            case cdf_compression_type::rle_compression:
                cpr.record.pCount = 1;
                cpr.record.cParms.push_back(0);
                break;
            case cdf_compression_type::gzip_compression:
                cpr.record.pCount = 1;
                cpr.record.cParms.push_back(checked_gzip_level(gzip_level));
                break;
#ifdef CDFPP_USE_ZSTD
            case cdf_compression_type::zstd_compression:
                cpr.record.pCount = 1;
                cpr.record.cParms.push_back(zstd::compression_level);
                break;
#endif
#ifdef CDFPP_USE_BLOSC2
            case cdf_compression_type::blosc2_compression:
                cpr.record.pCount = 1;
                cpr.record.cParms.push_back(blosc2::compression_level);
                break;
#endif
            default:
                throw std::invalid_argument { "Unsupported compression algorithm" };
                break;
        }
        update_size(cpr);
        return cpr;
    }

    inline int32_t attribute_entry_num_elements(const data_t& entry)
    {
        return visit(
            entry, [](const cdf_none&) -> int32_t { return 0; },
            [](const auto& v) -> int32_t { return std::size(v); });
    }

    template <typename T>
    [[nodiscard]] int32_t count_strings(const no_init_vector<T>& text)
    {
        constexpr std::string_view delimiter { "\\N " };
        const auto next_delimiter = [&](auto from)
        { return std::search(from, std::cend(text), std::cbegin(delimiter), std::cend(delimiter)); };
        int32_t count = 1;
        for (auto found = next_delimiter(std::cbegin(text)); found != std::cend(text);
             found = next_delimiter(std::next(found, std::size(delimiter))))
            count += 1;
        return count;
    }

    // NASA's NumStrings: strings joined by "\N " in a variable entry, 0 for anything else.
    // https://spdf.gsfc.nasa.gov/pub/software/cdf/doc/cdf_Internal_Format.pdf (AEDR)
    [[nodiscard]] inline int32_t variable_entry_num_strings(const data_t& entry)
    {
        return visit(
            entry, [](const no_init_vector<char>& v) { return count_strings(v); },
            [](const no_init_vector<unsigned char>& v) { return count_strings(v); },
            [](const auto&) -> int32_t { return 0; });
    }

    inline void create_file_attributes_records(const CDF& cdf, saving_context& svg_ctx)
    {
        for (const auto& [name, original] : cdf.attributes)
        {
            const auto& attribute = in_utf8(original, svg_ctx.utf8_attributes);
            int32_t index = std::size(svg_ctx.body.file_attributes)
                + std::size(svg_ctx.body.variable_attributes);
            auto& fac = svg_ctx.body.file_attributes.emplace_back(file_attribute_ctx { index,
                &attribute,
                cdf_ADR_t<v3x_tag> { {}, 0, 0, cdf_attr_scope::global, index,
                    static_cast<int32_t>(attribute.size()),
                    static_cast<int32_t>(attribute.size()) - 1, { 0 }, 0, 0, -1, { -1 }, { name } },
                {} });
            update_size(fac.adr);
            int32_t value_index = 0UL;
            for (const auto& data : attribute)
            {
                auto& aedr = fac.aedrs.emplace_back(cdf_AgrEDR_t<v3x_tag> {
                    {}, 0, index, data.type(), value_index, 0, 0, 0, 0, -1, -1, {} });
                aedr.record.NumElements = attribute_entry_num_elements(data);
                value_index += 1;
                update_size(aedr, aedr.record.NumElements * cdf_type_size(aedr.record.DataType));
            }
        }
    }

    // Numbers the attribute after the ones already declared, unless it is one of them.
    inline variable_attribute_ctx& declare_variable_attribute(
        const std::string& name, saving_context& svg_ctx)
    {
        if (svg_ctx.body.variable_attributes.count(name) == 0)
        {
            int32_t index = std::size(svg_ctx.body.file_attributes)
                + std::size(svg_ctx.body.variable_attributes);
            svg_ctx.body.variable_attributes[name] = variable_attribute_ctx { index, {},
                cdf_ADR_t<v3x_tag> { {}, 0, 0, cdf_attr_scope::variable, index, 0, -1, 0, 0, 0, 0,
                    -1, { name } },
                {} };
            update_size(svg_ctx.body.variable_attributes[name].adr);
        }
        return svg_ctx.body.variable_attributes[name];
    }

    inline void declare_variable_attributes(const CDF& cdf, saving_context& svg_ctx)
    {
        for (const auto& name : cdf.declared_variable_attributes)
            declare_variable_attribute(name, svg_ctx);
    }

    inline void create_variable_attributes_records(
        const Variable& source, const variable_ctx& variable, saving_context& svg_ctx)
    {
        for (const auto& [name, original] : source.attributes)
        {
            const auto& attribute = in_utf8(
                original, source, *variable.variable, svg_ctx.utf8_variable_attributes);
            auto& vac = declare_variable_attribute(name, svg_ctx);
            vac.attrs.push_back(&attribute);
            const auto& data = *attribute;
            auto& aedr = vac.aedrs.emplace_back(cdf_AzEDR_t<v3x_tag> { {}, 0, vac.adr.record.num,
                data.type(), static_cast<int32_t>(variable.number), 0, 0, 0, 0, -1, -1, {} });
            aedr.record.NumStrings = variable_entry_num_strings(data);
            aedr.record.NumElements = attribute_entry_num_elements(data);
            update_size(aedr, aedr.record.NumElements * cdf_type_size(aedr.record.DataType));
            vac.adr.record.MAXzEntries = std::max(vac.adr.record.MAXzEntries, aedr.record.Num);
            vac.adr.record.NzEntries = std::size(vac.aedrs);
        }
    }

    inline void populate_variable_geometry(const Variable& variable, cdf_zVDR_t<v3x_tag>& vdr)
    {
        if (is_string(variable.type()))
        {
            vdr.NumElems = variable.shape().back();
            vdr.zNumDims
                = std::max(int32_t { 0 }, static_cast<int32_t>(std::size(variable.shape())) - 2);
        }
        else
        {
            vdr.NumElems = 1;
            vdr.zNumDims
                = std::max(int32_t { 0 }, static_cast<int32_t>(std::size(variable.shape())) - 1);
        }
        if (vdr.zNumDims > 0)
        {
            vdr.zDimSizes.resize(vdr.zNumDims);
            vdr.DimVarys.resize(vdr.zNumDims);
            for (auto i = 0L; i < vdr.zNumDims; i++)
            {
                vdr.zDimSizes[i] = variable.shape()[i + 1];
                vdr.DimVarys[i] = -1;
            }
        }
        vdr.MaxRec = variable.len() - 1;
    }

    // Needs the geometry: the pad value is one element, NumElems values of the variable's type.
    inline void populate_pad_value(
        const Variable& variable, cdf_zVDR_t<v3x_tag>& vdr, const file_layout& layout)
    {
        const auto& pad = variable.pad_value();
        if (!pad)
            return;
        const auto element_size
            = cdf_type_size(vdr.DataType) * static_cast<std::size_t>(vdr.NumElems);
        if (pad->type() != vdr.DataType or pad->bytes() != element_size)
            throw std::invalid_argument { fmt::format(
                "The pad value of '{}' ({}, {} bytes) doesn't fit the variable ({}, {} bytes)",
                variable.name(), cdf_type_str(pad->type()), pad->bytes(),
                cdf_type_str(vdr.DataType), element_size) };
        vdr.Flags |= 2;
        vdr.PadValues.resize(element_size);
        std::memcpy(vdr.PadValues.data(), layout.value(*pad).bytes_ptr(), element_size);
    }

    inline typename variable_ctx::values_records_t make_values_record(const Variable& v,
        const std::size_t records_in_vvr, const std::size_t record_size,
        const std::size_t first_record, const file_layout& layout)
    {
        if (v.compression_type() == cdf_compression_type::no_compression)
        {
            auto vvr = record_wrapper<cdf_VVR_t<v3x_tag>> {};
            update_size(vvr, records_in_vvr * record_size);
            return vvr;
        }
        else
        {
            auto cvvr = record_wrapper<cdf_CVVR_t<v3x_tag>> {};
            const auto in_file_layout = layout.matches_memory(v)
                ? data_t {}
                : layout.records(v, first_record, records_in_vvr, record_size);
            const auto records = layout.matches_memory(v)
                ? std::string_view { v.bytes_ptr() + first_record * record_size,
                      records_in_vvr * record_size }
                : std::string_view { in_file_layout.bytes_ptr(), in_file_layout.bytes() };
            auto compressed = compression::deflate(v.compression_type(), v.compression_level(),
                records, cdf_type_size(v.type()), record_size);
            cvvr.record.data.resize(std::size(compressed));
            std::memcpy(cvvr.record.data.data(), compressed.data(), std::size(compressed));
            cvvr.record.cSize = std::size(cvvr.record.data);
            update_size(cvvr);
            return cvvr;
        }
    }

    // Compressed variables are cut in blocks of about this size, so readers can decompress them
    // on several threads, or only the part they need. On CDAWeb data, the compressed size stays
    // within 0.1% of one block per variable, for gzip, zstd and blosc2.
    inline constexpr std::size_t compressed_block_bytes = 256 * 1024;
    // An arbitrary limit, for uncompressed variables.
    inline constexpr std::size_t uncompressed_block_bytes = 1 << 30;

    inline std::size_t record_size_of(const Variable& variable)
    {
        const auto& shape = variable.shape();
        if (std::size(shape) < 2)
            return cdf_type_size(variable.type());
        return std::max(std::size_t { 1 }, flat_size(std::cbegin(shape) + 1, std::cend(shape)))
            * cdf_type_size(variable.type());
    }

    inline std::size_t records_per_block(const Variable& variable, std::size_t record_size)
    {
        const auto block_bytes = variable.compression_type() == cdf_compression_type::no_compression
            ? uncompressed_block_bytes
            : compressed_block_bytes;
        return std::max(std::size_t { 1 }, block_bytes / record_size);
    }

    // NASA's library reports a VXR with more than 10 entries as corrupted; it writes 7 itself
    // (see NUM_VXR_ENTRIES in cdflib's cdfwrite.py). Longer variables get a chain of VXRs.
    inline constexpr std::size_t max_vxr_entries = 7;

    // A block never spans virtual records: they are the ones no block holds.
    inline std::vector<record_range> blocks_of(
        const std::vector<record_range>& stored, std::size_t per_block)
    {
        std::vector<record_range> blocks;
        for (const auto& [first, last] : stored)
            for (auto block = first; block <= last; block += per_block)
                blocks.push_back({ block, std::min(last, block + per_block - 1) });
        return blocks;
    }

    inline void create_vxrs(variable_ctx& var_ctx)
    {
        for (std::size_t block = 0; block < std::size(var_ctx.blocks); ++block)
        {
            if (block % max_vxr_entries == 0)
                var_ctx.vxrs.emplace_back(cdf_VXR_t<v3x_tag> { {}, 0, 0, 0, {}, {}, {} });
            auto& vxr = var_ctx.vxrs.back().record;
            vxr.First.push_back(static_cast<int32_t>(var_ctx.blocks[block].first));
            vxr.Last.push_back(static_cast<int32_t>(var_ctx.blocks[block].last));
        }
        for (auto& vxr : var_ctx.vxrs)
        {
            vxr.record.Offset.resize(std::size(vxr.record.First));
            vxr.record.Nentries = static_cast<int32_t>(std::size(vxr.record.First));
            vxr.record.NusedEntries = vxr.record.Nentries;
            update_size(vxr);
        }
    }

    inline void create_values_records(const Variable& variable, variable_ctx& var_ctx,
        std::size_t record_size, std::size_t per_block, const file_layout& layout)
    {
        const std::size_t records = variable.len();
        const auto stored = variable.stored_records();
        // NASA's library fails to read the records after the last one a file stores.
        if (stored.empty() or stored.back().last != records - 1)
            throw std::invalid_argument { fmt::format(
                "The last record of '{}' is virtual: a file must store it", variable.name()) };
        var_ctx.blocks = blocks_of(stored, per_block);
        create_vxrs(var_ctx);
        var_ctx.values_records.resize(std::size(var_ctx.blocks));
        const bool worth_threads = variable.compression_type() != cdf_compression_type::no_compression
            && records * record_size >= parallel::min_bytes_worth_threads;
        parallel::for_each_index(std::size(var_ctx.blocks),
            worth_threads ? parallel::hardware_threads() : 1,
            [&](std::size_t block)
            {
                const auto [first, last] = var_ctx.blocks[block];
                var_ctx.values_records[block]
                    = make_values_record(variable, last - first + 1, record_size, first, layout);
            });
    }

    inline void create_variables_records(const CDF& cdf, saving_context& svg_ctx)
    {
        for (const auto& [name, original] : cdf.variables)
        {
            if (original.len() and original.bytes() == 0)
                throw std::invalid_argument { fmt::format(
                    "The records of '{}' hold no value: a CDF dimension can't have size 0", name) };
            const auto& variable = in_utf8(original, svg_ctx.utf8_variables);
            int32_t index = std::size(svg_ctx.body.variables);
            auto& var_ctx = svg_ctx.body.variables.emplace_back(
                variable_ctx { .compression = variable.compression_type(),
                    .number = index,
                    .variable = &variable,
                    .vdr = cdf_zVDR_t<v3x_tag> { .header = {},
                        .VDRnext = 0,
                        .DataType = variable.type(),
                        .MaxRec = 0,
                        .VXRhead = 0,
                        .VXRtail = 0,
                        .Flags = !variable.is_nrv(),
                        .SRecords = static_cast<int32_t>(variable.sparse_records()),
                        .rfuB = { 0 },
                        .rfuC = { -1 },
                        .rfuF = { -1 },
                        .NumElems = 0,
                        .Num = index,
                        .CPRorSPRoffset = 0,
                        .BlockingFactor = 0,
                        .Name = { name },
                        .zNumDims = 0,
                        .zDimSizes = {},
                        .DimVarys = {},
                        .PadValues = {} },
                    .vxrs = {},
                    .values_records {},
                    .cpr = std::nullopt });

            populate_variable_geometry(variable, var_ctx.vdr.record);
            populate_pad_value(variable, var_ctx.vdr.record, svg_ctx.body.layout);
            // An empty variable may have no shape at all, hence no record size.
            const auto record_size = variable.len() ? record_size_of(variable) : 0;
            const auto per_block = variable.len() ? records_per_block(variable, record_size) : 0;
            if (variable.compression_type() != cdf_compression_type::no_compression)
            {
                var_ctx.cpr = make_cpr(variable.compression_type(), variable.compression_level());
                var_ctx.vdr.record.Flags |= 1 << 2;
                var_ctx.vdr.record.BlockingFactor = static_cast<int32_t>(per_block);
            }
            update_size(var_ctx.vdr);
            if (variable.len())
                create_values_records(
                    variable, var_ctx, record_size, per_block, svg_ctx.body.layout);
            create_variable_attributes_records(original, var_ctx, svg_ctx);
        }
    }


} // namespace


}
