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
#include "./records-loading.hpp"
#include "cdfpp/cdf-data.hpp"
#include "cdfpp/cdf-parallel.hpp"
#include <cpp_utils/containers/no_init_vector.hpp>
using cpp_utils::containers::no_init_vector;
#include "cdfpp/variable.hpp"
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <limits>
#include <numeric>
#include <unordered_set>
#include <vector>

namespace cdf::io::variable
{
namespace
{
    [[nodiscard]] inline std::size_t checked_product(std::size_t a, std::size_t b)
    {
        if (b != 0 && a > std::numeric_limits<std::size_t>::max() / b)
            throw std::runtime_error { "corrupt CDF: a variable is bigger than memory can be" };
        return a * b;
    }

    [[nodiscard]] std::size_t var_record_size(const no_init_vector<uint32_t>& shape, CDF_Types type)
    {
        return std::accumulate(
            std::cbegin(shape), std::cend(shape), cdf_type_size(type), checked_product);
    }

    // The format stores these as signed numbers, but no file can mean a negative one. MaxRec is -1
    // for a variable without records.
    template <typename cdf_vdr_t>
    void check_counts(const cdf_vdr_t& vdr, std::size_t offset)
    {
        bool valid = vdr.MaxRec >= -1 && vdr.NumElems >= 0;
        if constexpr (requires { vdr.zDimSizes; })
            valid = valid
                && std::none_of(std::cbegin(vdr.zDimSizes), std::cend(vdr.zDimSizes),
                    [](int32_t size) { return size < 0; });
        if (!valid)
            throw_corrupt(offset, "describes a variable with a negative size");
    }

    template <cdf_r_z type, typename cdf_vdr_t, typename context_t>
    no_init_vector<uint32_t> get_variable_dimensions(const cdf_vdr_t& vdr, context_t& context)
    {
        if constexpr (type == cdf_r_z::z)
        {

            no_init_vector<uint32_t> shape;
            if (vdr.zNumDims)
            {
                std::copy_if(std::cbegin(vdr.zDimSizes), std::cend(vdr.zDimSizes),
                    std::back_inserter(shape),
                    [DimVarys = vdr.DimVarys.begin()]([[maybe_unused]] const auto& v) mutable
                    {
                        bool vary = *DimVarys != 0;
                        DimVarys++;
                        return vary;
                    });
            }
            if (vdr.DataType == cdf::CDF_Types::CDF_CHAR
                or vdr.DataType == cdf::CDF_Types::CDF_UCHAR)
            {
                shape.push_back(vdr.NumElems);
            }
            return shape;
        }
        else
        {
            no_init_vector<uint32_t> shape;
            if (std::size(vdr.DimVarys) != 0)
            {
                std::copy_if(std::cbegin(context.gdr.rDimSizes), std::cend(context.gdr.rDimSizes),
                    std::back_inserter(shape),
                    [DimVarys = vdr.DimVarys.begin()]([[maybe_unused]] const auto& v) mutable
                    {
                        bool vary = *DimVarys != 0;
                        DimVarys++;
                        return vary;
                    });
            }
            if (vdr.DataType == cdf::CDF_Types::CDF_CHAR
                or vdr.DataType == cdf::CDF_Types::CDF_UCHAR)
            {
                shape.push_back(vdr.NumElems);
            }
            if (std::size(shape) == 0)
            {
                return { 1 };
            }
            return shape;
        }
    }


    template <typename cdf_version_tag_t, typename buffer_t>
    inline void load_vvr_data(buffer_t& stream, std::size_t offset, std::size_t size,
        const cdf_VVR_t<cdf_version_tag_t>& vvr, char* const data)
    {
        stream.read(
            data, offset + sizeof(vvr.header.record_size) + sizeof(vvr.header.record_type), size);
    }

    // A VVR or CVVR: the records it holds, where it is in the file, and its size on disk.
    struct values_block
    {
        record_range records;
        std::size_t file_offset;
        std::size_t block_record_size;
    };

    // A remote buffer fetches all the headers of a VXR's children in one batch.
    template <typename cdf_version_tag_t, typename stream_t>
    void prefetch_child_headers(const stream_t& stream, const cdf_VXR_t<cdf_version_tag_t>& vxr)
    {
        if constexpr (requires { stream.ensure(std::span<const cpp_utils::io::byte_range> {}); })
        {
            std::vector<cpp_utils::io::byte_range> headers;
            for (int32_t i = 0; i < vxr.NusedEntries; i++)
                headers.push_back({ static_cast<std::size_t>(vxr.Offset[i]),
                    record_header_size<cdf_version_tag_t> });
            stream.ensure(std::span<const cpp_utils::io::byte_range> { headers });
        }
    }

    // A remote buffer fetches every block before decoding starts, on the calling thread.
    template <typename stream_t>
    void prefetch_blocks(const stream_t& stream, const std::vector<values_block>& blocks)
    {
        if constexpr (requires { stream.ensure(std::span<const cpp_utils::io::byte_range> {}); })
        {
            std::vector<cpp_utils::io::byte_range> extents;
            for (const auto& block : blocks)
                extents.push_back({ block.file_offset, block.block_record_size });
            if (testing_skip_last_block_prefetch && !extents.empty())
                extents.pop_back();
            stream.ensure(std::span<const cpp_utils::io::byte_range> { extents });
        }
    }

    template <typename cdf_version_tag_t>
    void check_entries(const cdf_VXR_t<cdf_version_tag_t>& vxr, std::size_t offset)
    {
        if (vxr.NusedEntries < 0 || vxr.NusedEntries > vxr.Nentries)
            throw_corrupt(offset, "is an index with more used entries than entries");
        for (int32_t i = 0; i < vxr.NusedEntries; i++)
            if (vxr.First[i] < 0 || vxr.Last[i] < vxr.First[i])
                throw_corrupt(offset, "is an index of impossible records");
    }

    // Visits the VVRs and CVVRs of a variable, following its tree of VXRs. Reads only their
    // headers: loading a VVR/CVVR would copy its data.
    template <typename cdf_version_tag_t, typename stream_t>
    struct blocks_visitor
    {
        // The CDF library makes trees of a few levels, most files have only one. Nested VXRs need
        // more than a loop_detector: several entries can lead to the same one.
        static constexpr int max_depth = 64;

        stream_t& stream;
        bool prefetch_headers;
        std::unordered_set<std::size_t> visited_nested {};

        // on_block returns whether to go on.
        template <typename on_block_t>
        bool visit(std::size_t vxr_offset, on_block_t& on_block, int depth = 0)
        {
            loop_detector chain;
            while (vxr_offset != 0)
            {
                chain.visit(vxr_offset);
                if (depth > 0 && (depth > max_depth || !visited_nested.insert(vxr_offset).second))
                    throw_corrupt(vxr_offset, "is linked in a loop");
                cdf_VXR_t<cdf_version_tag_t> vxr;
                load_record(vxr, stream, vxr_offset);
                check_entries(vxr, vxr_offset);
                if (prefetch_headers)
                    prefetch_child_headers(stream, vxr);
                for (int32_t i = 0; i < vxr.NusedEntries; i++)
                    if (!visit_entry(vxr, i, on_block, depth))
                        return false;
                vxr_offset = static_cast<std::size_t>(vxr.VXRnext);
            }
            return true;
        }

    private:
        template <typename on_block_t>
        bool visit_entry(
            const cdf_VXR_t<cdf_version_tag_t>& vxr, int32_t i, on_block_t& on_block, int depth)
        {
            const auto offset = static_cast<std::size_t>(vxr.Offset[i]);
            cdf_mutable_variable_record_t<cdf_version_tag_t> rec {};
            load_record(rec.header, stream, offset);
            switch (rec.header.record_type)
            {
                case cdf_record_type::VVR:
                case cdf_record_type::CVVR:
                    return on_block(values_block {
                        { static_cast<std::size_t>(vxr.First[i]),
                            static_cast<std::size_t>(vxr.Last[i]) },
                        offset, static_cast<std::size_t>(rec.header.record_size) });
                case cdf_record_type::VXR:
                    return visit(offset, on_block, depth + 1);
                default:
                    throw std::runtime_error {
                        "Error loading variable data expecting VVR, CVVR or VXR"
                    };
            }
        }
    };

    template <typename cdf_version_tag_t, typename stream_t>
    std::vector<values_block> list_var_blocks(stream_t& stream, std::size_t vxr_head)
    {
        std::vector<values_block> blocks;
        const auto add = [&](const values_block& block)
        {
            blocks.push_back(block);
            return true;
        };
        blocks_visitor<cdf_version_tag_t, stream_t> { stream, true }.visit(vxr_head, add);
        return blocks;
    }

    [[nodiscard]] inline std::vector<record_range> records_of(
        const std::vector<values_block>& blocks)
    {
        std::vector<record_range> records(std::size(blocks));
        std::ranges::transform(blocks, std::begin(records), &values_block::records);
        return records;
    }

    // A block can hold more than what is wanted, when it has records past the variable's last one.
    // Decompressors need room for all of it.
    template <typename compressed_t>
    [[nodiscard]] bool inflate_block(cdf_compression_type compression_type,
        const compressed_t& compressed, std::size_t block_size, char* output, std::size_t wanted)
    {
        if (block_size == wanted)
            return decompression::inflate(compression_type, compressed, output, wanted) == wanted;
        no_init_vector<char> block(std::min(
            block_size, decompression::max_inflated_size(compression_type, std::size(compressed))));
        if (decompression::inflate(compression_type, compressed, block.data(), std::size(block))
            < wanted)
            return false;
        std::memcpy(output, block.data(), wanted);
        return true;
    }

    // The block goes at the place of its first record: a file may leave records out (sparse
    // records), so blocks are not necessarily back to back.
    template <typename cdf_version_tag_t, typename stream_t>
    void load_block(stream_t& stream, const values_block& block, char* data, std::size_t data_len,
        std::size_t record_size, const cdf_compression_type compression_type)
    {
        const auto& [first, last] = block.records;
        const std::size_t offset = first * record_size;
        // Exactly this block's records: libdeflate may write scratch bytes anywhere in the space
        // it is given, which would land on a neighbour block decompressed by another thread.
        const auto block_size = checked_product(last - first + 1, record_size);
        const auto size = std::min(block_size, data_len - offset);
        cdf_mutable_variable_record_t<cdf_version_tag_t> cvvr_or_vvr {};
        load_mut_record(cvvr_or_vvr, stream, block.file_offset);
        using vvr_t = typename decltype(cvvr_or_vvr)::vvr_t;
        using cvvr_t = typename decltype(cvvr_or_vvr)::cvvr_t;
        cvvr_or_vvr.visit(
            [&](const vvr_t& vvr) -> void {
                if (size > vvr.data_size())
                    throw_corrupt(block.file_offset, "holds fewer values than its index declares");
                load_vvr_data<cdf_version_tag_t>(
                    stream, block.file_offset, size, vvr, data + offset);
            },
            [&](const cvvr_t& cvvr) -> void {
                if (!inflate_block(compression_type, cvvr.data, block_size, data + offset, size))
                    throw_corrupt(block.file_offset, "can't be decompressed");
            },
            [](const auto&) -> void {
                throw std::runtime_error { "Error loading variable data expecting VVR or CVVR" };
            });
    }

    template <typename cdf_version_tag_t, typename stream_t>
    void load_blocks(stream_t& stream, std::vector<values_block>& blocks, char* data,
        std::size_t data_len, std::size_t record_size, const cdf_compression_type compression_type)
    {
        std::erase_if(blocks, [record_count = data_len / record_size](const values_block& block)
            { return block.records.first >= record_count; });
        // Blocks write to disjoint parts of data, so they can be decompressed in any order.
        const bool worth_threads = compression_type != cdf_compression_type::no_compression
            && data_len >= parallel::min_bytes_worth_threads;
        prefetch_blocks(stream, blocks);
        if (worth_threads)
            parallel::fault_in(data, data_len);
        parallel::for_each_index(std::size(blocks), worth_threads ? parallel::hardware_threads() : 1,
            [&](std::size_t i) {
                const no_fetch_scope no_fetch;
                load_block<cdf_version_tag_t>(
                    stream, blocks[i], data, data_len, record_size, compression_type);
            });
    }

    // How to fill the records a file doesn't store, as NASA's library does (CDF User's Guide,
    // "Sparse Records" and "Pad Values"): the previous stored record for previous-missing sparse
    // records, when there is one; otherwise `value`, one element in the file's byte order.
    struct missing_records_t
    {
        bool repeat_previous = false;
        std::vector<char> value;
    };

    inline void fill_missing_records(char* data, std::size_t record_count, std::size_t record_size,
        std::vector<record_range>& stored, const missing_records_t& missing)
    {
        const auto fill = [&](std::size_t from, std::size_t to)
        {
            if (from >= to)
                return;
            if (missing.repeat_previous && from > 0)
            {
                for (auto record = from; record < to; ++record)
                    std::memcpy(data + record * record_size, data + (from - 1) * record_size,
                        record_size);
            }
            else if (!missing.value.empty())
            {
                const auto end = to * record_size;
                for (auto byte = from * record_size; byte < end; byte += std::size(missing.value))
                    std::memcpy(data + byte, missing.value.data(),
                        std::min(std::size(missing.value), end - byte));
            }
        };
        std::ranges::sort(stored, { }, &record_range::first);
        std::size_t next = 0;
        for (const auto& block : stored)
        {
            fill(next, std::min(block.first, record_count));
            next = std::max(next, block.last + 1);
        }
        fill(next, record_count);
    }

    // CDF User's Guide, table 2.8 "Default Pad Values", in native byte order.
    inline std::vector<char> default_pad_value(CDF_Types type, std::size_t num_elements)
    {
        using enum CDF_Types;
        const auto bytes_of = [](auto value)
        {
            std::vector<char> bytes(sizeof(value));
            std::memcpy(bytes.data(), &value, sizeof(value));
            return bytes;
        };
        switch (type)
        {
            case CDF_BYTE:
            case CDF_INT1:
                return bytes_of(int8_t { -127 });
            case CDF_UINT1:
                return bytes_of(uint8_t { 254 });
            case CDF_INT2:
                return bytes_of(int16_t { -32767 });
            case CDF_UINT2:
                return bytes_of(uint16_t { 65534 });
            case CDF_INT4:
                return bytes_of(int32_t { -2147483647 });
            case CDF_UINT4:
                return bytes_of(uint32_t { 4294967294U });
            case CDF_INT8:
            case CDF_TIME_TT2000:
                return bytes_of(int64_t { -9223372036854775807LL });
            case CDF_REAL4:
            case CDF_FLOAT:
                return bytes_of(-1.0e30f);
            case CDF_REAL8:
            case CDF_DOUBLE:
                return bytes_of(-1.0e30);
            case CDF_EPOCH:
                return bytes_of(0.0);
            case CDF_EPOCH16:
                return std::vector<char>(2 * sizeof(double), 0);
            case CDF_CHAR:
            case CDF_UCHAR:
            {
                std::vector<char> text(num_elements, '\0');
                if (!text.empty())
                    text[0] = ' ';
                return text;
            }
            default:
                return {};
        }
    }

    // One element of `type`, from native byte order to the file's (a byte swap undoes itself).
    inline std::vector<char> to_file_byte_order(
        std::vector<char> value, CDF_Types type, cdf_encoding encoding)
    {
        // A typeless variable has an empty pad value, and memcpy must not get its null pointer.
        if (value.empty())
            return value;
        data_t data = new_data_container(std::size(value), type);
        std::memcpy(data.bytes_ptr(), value.data(), std::size(value));
        data = load_values<false>(std::move(data), encoding);
        std::memcpy(value.data(), data.bytes_ptr(), std::size(value));
        return value;
    }

    template <typename VDR_t, typename stream_t>
    data_t load_var_data(stream_t& stream, const VDR_t& vdr, const std::size_t record_size,
        const uint32_t record_count, const cdf_compression_type compression_type,
        missing_records_t missing, cdf_encoding encoding)
    {
        const auto data_len = checked_product(record_count, record_size);
        using version_t = typename VDR_t::cdf_version_t;
        data_t data = new_data_container(data_len, vdr.DataType);
        if (data_len == 0)
            return data;
        auto blocks = list_var_blocks<version_t>(stream, static_cast<std::size_t>(vdr.VXRhead));
        load_blocks<version_t>(
            stream, blocks, data.bytes_ptr(), data_len, record_size, compression_type);
        // Only now: a damaged file can declare a text of 2 GB, and blocks that can't hold it.
        if (missing.value.empty())
            missing.value = to_file_byte_order(
                default_pad_value(vdr.DataType, static_cast<std::size_t>(vdr.NumElems)),
                vdr.DataType, encoding);
        auto stored = records_of(blocks);
        fill_missing_records(data.bytes_ptr(), record_count, record_size, stored, missing);
        return data;
    }

    template <typename VDR_t>
    [[nodiscard]] std::size_t element_size_of(const VDR_t& vdr)
    {
        return cdf_type_size(vdr.DataType) * static_cast<std::size_t>(std::max(vdr.NumElems, 1));
    }

    template <typename VDR_t>
    [[nodiscard]] bool declares_pad_value(const VDR_t& vdr)
    {
        return (vdr.Flags & 2) && std::size(vdr.PadValues) != 0
            && std::size(vdr.PadValues) == element_size_of(vdr);
    }

    template <typename VDR_t>
    [[nodiscard]] std::optional<data_t> pad_value_of(const VDR_t& vdr, cdf_encoding encoding)
    {
        if (!declares_pad_value(vdr))
            return std::nullopt;
        data_t pad = new_data_container(std::size(vdr.PadValues), vdr.DataType);
        std::memcpy(pad.bytes_ptr(), vdr.PadValues.data(), std::size(vdr.PadValues));
        return load_values<false>(std::move(pad), encoding);
    }

    // FILLVAL when the variable has one of its own type (NASA's library since 3.8), else the pad
    // value the file declares, else nothing: load_var_data takes the default of the type.
    template <typename VDR_t>
    missing_records_t missing_records_for(const VDR_t& vdr,
        const cdf_map<std::string, VariableAttribute>& attributes, cdf_encoding encoding)
    {
        const auto element_size = element_size_of(vdr);
        missing_records_t missing { .repeat_previous = vdr.SRecords == 2, .value = {} };
        if (const auto fillval = attributes.find("FILLVAL"); fillval != std::cend(attributes)
            and cdf_type_size((*fillval->second).type()) == cdf_type_size(vdr.DataType)
            and (*fillval->second).bytes() == element_size)
        {
            const auto& value = *fillval->second;
            missing.value = to_file_byte_order(
                { value.bytes_ptr(), value.bytes_ptr() + value.bytes() }, vdr.DataType, encoding);
        }
        else if (declares_pad_value(vdr))
        {
            missing.value.assign(std::cbegin(vdr.PadValues), std::cend(vdr.PadValues));
        }
        return missing;
    }


    // Counts the leaf VVR/CVVR blocks reachable from a variable's VXR head, stopping
    // early once `limit` is reached (callers only need contiguous ⟺ count <= 1). Reads
    // index records only — no variable data — so it is cheap and works in lazy mode.
    template <typename cdf_version_tag_t, typename stream_t>
    std::size_t count_var_blocks(stream_t stream, std::size_t vxr_head, std::size_t limit = 2)
    {
        std::size_t count = 0UL;
        const auto add = [&](const values_block&) { return ++count < limit; };
        blocks_visitor<cdf_version_tag_t, stream_t> { stream, false }.visit(vxr_head, add);
        return count;
    }

    template <typename stream_t, typename VDR_t>
    struct defered_variable_loader
    {
        defered_variable_loader(stream_t stream, cdf_encoding encoding, VDR_t vdr,
            uint32_t record_count, std::size_t record_size, cdf_compression_type compression,
            missing_records_t missing)
                : p_stream { stream }
                , p_encoding { encoding }
                , p_vdr { vdr }
                , p_record_count { record_count }
                , p_record_size { record_size }
                , p_compression { compression }
                , p_missing { std::move(missing) }
        {
        }

        // Text values keep their bytes: converting Latin-1 to UTF-8 adds some, and the elements of
        // a variable have a fixed width. Only attributes are converted.
        inline data_t operator()()
        {
            return load_values<false>(
                load_var_data(this->p_stream, this->p_vdr, this->p_record_size,
                    this->p_record_count, p_compression, p_missing, p_encoding),
                this->p_encoding);
        }

    private:
        stream_t p_stream;
        cdf_encoding p_encoding;
        VDR_t p_vdr;
        uint32_t p_record_count;
        std::size_t p_record_size;
        cdf_compression_type p_compression;
        missing_records_t p_missing;
    };

    // Read an unknown value as no sparse records rather than casting it to an out of range enum.
    template <typename VDR_t>
    [[nodiscard]] cdf_sparse_records sparse_records_of(const VDR_t& vdr) noexcept
    {
        if (vdr.SRecords == 1 || vdr.SRecords == 2)
            return static_cast<cdf_sparse_records>(vdr.SRecords);
        return cdf_sparse_records::no_sparse_records;
    }

    template <cdf_r_z type, typename cdf_version_tag_t, typename context_t>
    bool load_all_Vars(context_t& context, common::cdf_repr& cdf, bool lazy_load = false)
    {
        std::for_each(begin_VDR<type>(context), end_VDR<type>(context),
            [&](const auto& blk)
            {
                const auto& [offset, vdr] = blk;
                {
                    check_counts(vdr, offset);
                    auto shape = get_variable_dimensions<type>(vdr, context);
                    const std::size_t record_size = var_record_size(shape, vdr.DataType);
                    const auto is_nrv = common::is_nrv(vdr);
                    const auto [compression_type, compression_level]
                        = [&, &stream = context, &vdr = vdr]()
                    {
                        if (common::is_compressed(vdr))
                        {
                            if (cdf_CPR_t<cdf_version_tag_t> CPR;
                                vdr.CPRorSPRoffset != static_cast<decltype(vdr.CPRorSPRoffset)>(-1)
                                && load_record(CPR, stream, vdr.CPRorSPRoffset))
                                return std::pair { CPR.cType, gzip_level(CPR) };
                        }
                        return std::pair { cdf_compression_type::no_compression,
                            default_gzip_level };
                    }();
                    const uint32_t record_count = [is_nrv, MaxRec = vdr.MaxRec]() -> uint32_t
                    {
                        if (is_nrv and MaxRec != -1)
                            return 1;
                        else
                        {
                            return static_cast<uint32_t>(MaxRec) + 1U;
                        }
                    }();
                    /*if ((vdr.DataType != CDF_Types::CDF_CHAR
                            and vdr.DataType != CDF_Types::CDF_UCHAR)
                        or !common::is_nrv(vdr))
                    {*/
                    shape.insert(std::cbegin(shape), record_count);
                    /*}*/
                    constexpr bool is_zvariable = (type == cdf_r_z::z);
                    auto block_counter
                        = [buffer = context.buffer,
                              vxr_head = static_cast<std::size_t>(vdr.VXRhead)]() -> std::size_t
                    { return count_var_blocks<cdf_version_tag_t>(buffer, vxr_head); };
                    static const cdf_map<std::string, VariableAttribute> no_attributes;
                    const auto* attributes = cdf.var_attributes_of(type, vdr.Num);
                    auto missing = missing_records_for(
                        vdr, attributes ? *attributes : no_attributes, context.encoding());
                    auto& variable = [&]() -> Variable&
                    {
                        if (lazy_load)
                            return common::add_variable(cdf, vdr.Name.value, vdr.Num,
                                lazy_data { defered_variable_loader<decltype(context.buffer),
                                                decltype(vdr)> {
                                                context.buffer, context.encoding(), vdr,
                                                record_count, record_size, compression_type,
                                                std::move(missing) },
                                    vdr.DataType },
                                std::move(shape), is_nrv, is_zvariable);
                        return common::add_variable(cdf, vdr.Name.value, vdr.Num,
                            load_values<false>(
                                load_var_data(context.buffer, vdr, record_size, record_count,
                                    compression_type, missing, context.encoding()),
                                context.encoding()),
                            std::move(shape), is_nrv, is_zvariable);
                    }();
                    variable.set_compression_type(compression_type);
                    variable.set_compression_level(compression_level);
                    variable.set_block_counter(std::move(block_counter));
                    variable.set_stored_records_lister(
                        [buffer = context.buffer,
                            vxr_head = static_cast<std::size_t>(vdr.VXRhead)]()
                        {
                            auto stream = buffer;
                            return records_of(list_var_blocks<cdf_version_tag_t>(stream, vxr_head));
                        });
                    variable.set_sparse_records(sparse_records_of(vdr));
                    variable.set_pad_value(pad_value_of(vdr, context.encoding()));
                }
            });
        return true;
    }
}

template <typename cdf_version_tag_t, typename context_t>
bool load_all(context_t& context, cdf::io::common::cdf_repr& cdf, bool lazy_load = false)
{
    return load_all_Vars<cdf_r_z::r, cdf_version_tag_t>(context, cdf, lazy_load)
        & load_all_Vars<cdf_r_z::z, cdf_version_tag_t>(context, cdf, lazy_load);
}

}
