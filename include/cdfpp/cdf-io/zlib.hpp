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
#include "../cdf-debug.hpp"
#include <cpp_utils/containers/no_init_vector.hpp>
using cpp_utils::containers::no_init_vector;
#include "../cdf-enums.hpp"
#include <algorithm>
#include <cstddef>
#include <limits>
#include <vector>
#define ZLIB_CONST
#include <zlib.h>


namespace cdf::io::zlib
{
namespace _internal
{

    inline constexpr std::size_t biggest_part = std::numeric_limits<uInt>::max();

    // zlib counts bytes with 32 bits, so it takes bigger buffers in several parts. `step` calls it
    // once, knowing whether it was given all the input and all the output. Returns the bytes
    // written, 0 on failure.
    template <typename step_t>
    CDF_WARN_UNUSED_RESULT std::size_t run_in_parts(z_stream& stream, std::size_t input_left,
        const std::size_t output_size, const std::size_t part, const step_t& step)
    {
        std::size_t output_left = output_size;
        const auto refill = [part](uInt& available, std::size_t& left)
        {
            if (available != 0)
                return;
            available = static_cast<uInt>(std::min(left, part));
            left -= available;
        };
        stream.avail_in = 0;
        stream.avail_out = 0;
        int ret = Z_OK;
        while (ret == Z_OK)
        {
            refill(stream.avail_in, input_left);
            refill(stream.avail_out, output_left);
            ret = step(stream, input_left == 0, output_left == 0);
        }
        return ret == Z_STREAM_END ? output_size - output_left - stream.avail_out : 0;
    }

    // Taken from:
    //   https://github.com/qpdf/qpdf/blob/master/libqpdf/Pl_Flate.cc
    template <typename T>
    CDF_WARN_UNUSED_RESULT std::size_t impl_inflate(const T& input, char* output,
        const std::size_t output_size, const std::size_t part = biggest_part)
    {

        z_stream fstream;
        fstream.zalloc = Z_NULL;
        fstream.zfree = Z_NULL;
        fstream.opaque = Z_NULL;
        fstream.avail_in = 0;
        fstream.next_in = reinterpret_cast<const Bytef*>(input.data());
        fstream.next_out = reinterpret_cast<Bytef*>(output);

        if (Z_OK != inflateInit2(&fstream, 32 + MAX_WBITS))
            return 0;

        const auto written = run_in_parts(fstream, std::size(input), output_size, part,
            [](z_stream& stream, bool all_input, bool all_output)
            { return ::inflate(&stream, all_input && all_output ? Z_FINISH : Z_NO_FLUSH); });
        inflateEnd(&fstream);
        return written;
    }

    template <typename T>
    CDF_WARN_UNUSED_RESULT no_init_vector<char> impl_deflate(
        const T& input, int level, const std::size_t part = biggest_part)
    {
        no_init_vector<char> result(std::max<std::size_t>(std::size(input), 16 * 1024));
        z_stream fstream;
        fstream.zalloc = Z_NULL;
        fstream.zfree = Z_NULL;
        fstream.opaque = Z_NULL;
        fstream.next_in = reinterpret_cast<const Bytef*>(input.data());
        fstream.next_out = reinterpret_cast<Bytef*>(result.data());
        if (Z_OK != deflateInit2(&fstream, level, Z_DEFLATED, 15 | 16, 6, Z_DEFAULT_STRATEGY))
            return {};
        const auto written = run_in_parts(fstream, std::size(input), std::size(result), part,
            [](z_stream& stream, bool all_input, bool)
            { return ::deflate(&stream, all_input ? Z_FINISH : Z_NO_FLUSH); });
        deflateEnd(&fstream);
        result.resize(written);
        result.shrink_to_fit();
        return result;
    }
}

template <typename T>
std::size_t gzinflate(const T& input, char* output, const std::size_t output_size)
{
    using namespace _internal;
    return impl_inflate(input, output, output_size);
}

template <typename T>
no_init_vector<char> gzdeflate(const T& input, int level = default_gzip_level)
{
    using namespace _internal;
    return impl_deflate(input, level);
}
}
