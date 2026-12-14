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
#include "../attribute.hpp"
#include "./endianness.hpp"
#include "./majority-swap.hpp"
#include "cdfpp/cdf-map.hpp"
#include "cdfpp/variable.hpp"
#include <assert.h>
#include <functional>
#include <tuple>
#include <type_traits>
#include <vector>

namespace cdf::io::common
{
// Not std::pair: cpp_utils::reflexion::count_members miscounts std::pair's member
// count (its piecewise_construct-tagged 3-argument constructor makes the "can this
// type be constructed with N args" arity probe succeed at N=3 instead of 2, since
// the probe's universal-conversion helper also matches std::piecewise_construct_t
// and std::tuple). A plain 2-member aggregate with the same .first/.second field
// names sidesteps that without any call-site changes.
struct magic_numbers_t
{
    using endianness = cdf::endianness::big_endian_t;
    uint32_t first;
    uint32_t second;
};
using version_t = std::pair<uint8_t, uint8_t>;

struct iso_8859_1_to_utf8_t
{
};
struct no_iso_8859_1_to_utf8_t
{
};

template <typename T>
inline constexpr bool with_iso_8859_1_to_utf8 = std::is_same_v<T, iso_8859_1_to_utf8_t>;

inline version_t cdf_version(const magic_numbers_t& magic)
{
    return { (magic.first >> 16) & 0xf, (magic.first >> 12) & 0xf };
}

inline bool is_v3x(const magic_numbers_t& magic)
{
    return cdf_version(magic).first >= 3;
}

inline bool is_cdf(const magic_numbers_t& magic_numbers) noexcept
{
    return (((magic_numbers.first & 0xfff00000) == 0xCDF00000)
               && (magic_numbers.second == 0xCCCC0001 || magic_numbers.second == 0x0000FFFF))
        || (magic_numbers.first == 0x0000FFFF && magic_numbers.second == 0x0000FFFF);
}

template <typename context_t>
bool is_cdf(const context_t& context) noexcept
{
    return is_cdf(context.magic);
}

template <typename T>
auto is_compressed(const T& magic_numbers) noexcept -> decltype(magic_numbers.second, true)
{
    return magic_numbers.second == 0xCCCC0001;
}

template <typename T>
auto is_compressed(const T& vdr) noexcept -> decltype(vdr.Flags, true)
{
    return (vdr.Flags & 4) == 4;
}

template <typename T>
auto is_nrv(const T& vdr) noexcept -> decltype(vdr.Flags, true)
{
    return (vdr.Flags & 1) == 0;
}

template <typename T>
auto majority(const T& cdr)
{
    if (cdr.Flags & 1)
        return cdf_majority::row;
    return cdf_majority::column;
}

template <typename src_endianess_t, typename buffer_t, typename container_t>
void load_values(buffer_t& buffer, std::size_t offset, container_t& output)
{
    buffer.read(reinterpret_cast<char*>(output.data()), offset,
        std::size(output) * sizeof(typename container_t::value_type));
    endianness::decode_v<src_endianess_t>(output.data(), std::size(output));
}


struct cdf_repr
{
    std::tuple<int32_t, int32_t, int32_t> distribution_version;
    cdf_map<std::string, Variable> variables;
    cdf_map<std::string, Attribute> attributes;
    // rVariables and zVariables are numbered independently: an entry number names a different
    // variable in each.
    std::vector<cdf_map<std::string, VariableAttribute>> r_var_attributes;
    std::vector<cdf_map<std::string, VariableAttribute>> z_var_attributes;
    cdf_majority majority;
    cdf_compression_type compression_type;
    int32_t compression_level = default_gzip_level;
    cdf_encoding encoding;
    cdf_checksum checksum;
    std::vector<std::string> declared_variable_attributes;
    int32_t leap_second_last_updated;
    bool lazy;
    cdf_repr(std::size_t r_var_count, std::size_t z_var_count)
            : r_var_attributes(r_var_count), z_var_attributes(z_var_count)
    {
    }
    cdf_repr(cdf_repr&&) = default;
    cdf_repr(const cdf_repr&) = delete;
    cdf_repr& operator=(const cdf_repr&) = delete;
    cdf_repr& operator=(cdf_repr&&) = default;
    [[nodiscard]] auto& var_attributes(cdf_r_z type) noexcept
    {
        return type == cdf_r_z::z ? z_var_attributes : r_var_attributes;
    }
    // A broken file can number a variable past the count its header declares.
    [[nodiscard]] cdf_map<std::string, VariableAttribute>* var_attributes_of(
        cdf_r_z type, std::size_t number) noexcept
    {
        auto& all = var_attributes(type);
        return number < std::size(all) ? &all[number] : nullptr;
    }
};

inline void add_global_attribute(cdf_repr& repr, const std::string& name, Attribute::attr_data_t&& data)
{
    repr.attributes[name] = Attribute { name, std::move(data) };
}

inline void add_var_attribute(cdf_repr& repr, cdf_r_z type,
    const std::vector<uint32_t>& variable_indexes, const std::string& name,
    std::vector<VariableAttribute::attr_data_t>&& data)
{
    assert(std::size(data) == std::size(variable_indexes));
    cdf_map<uint32_t, cdf_map<std::string, VariableAttribute::attr_data_t>> storage;
    for (auto index = 0UL; index < std::size(data); index++)
    {
        storage[variable_indexes[index]][name] = data[index];
    }
    auto& var_attributes = repr.var_attributes(type);
    for (auto& [v_index, attr] : storage)
    {
        // The format does not tie an entry to an existing variable.
        if (v_index >= std::size(var_attributes))
            continue;
        for (auto& [attr_name, attr_data] : attr)
        {
            var_attributes[v_index][attr_name]
                = VariableAttribute { attr_name, std::move(attr_data) };
        }
    }
}

// data is the values (Variable::var_data_t) or what loads them (lazy_data). The caller sets the
// rest of the variable's settings on the returned variable.
template <typename data_t>
inline Variable& add_variable(cdf_repr& repr, const std::string& name, std::size_t number,
    data_t&& data, Variable::shape_t&& shape, bool is_nrv, bool is_zvariable)
{
    repr.variables[name] = Variable { name, number, std::forward<data_t>(data), std::move(shape),
        repr.majority, is_nrv, cdf_compression_type::no_compression, is_zvariable };
    auto& variable = repr.variables[name];
    if (auto* attributes = repr.var_attributes_of(is_zvariable ? cdf_r_z::z : cdf_r_z::r, number))
        variable.attributes = std::move(*attributes);
    return variable;
}

}
