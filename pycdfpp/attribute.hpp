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
#if defined(_MSC_VER)
#pragma warning(push)
#pragma warning(disable : 4127) // warning C4127: Conditional expression is constant
#include <BaseTsd.h>
typedef SSIZE_T ssize_t;
#endif

#include <cdfpp/attribute.hpp>
#include <cdfpp/cdf-data.hpp>
#include <cdfpp/cdf-enums.hpp>
#include <cdfpp/cdf-file.hpp>
#include <cdfpp/cdf-map.hpp>
#include <cdfpp/chrono/cdf-chrono.hpp>
#include <cpp_utils/containers/no_init_vector.hpp>
using cpp_utils::containers::no_init_vector;
#include <cdfpp_config.h>

#include <cdfpp/cdf-repr.hpp>

#include "chrono.hpp"
#include "collections.hpp"
#include "repr.hpp"

#include <fmt/core.h>

using namespace cdf;

#include <pybind11/iostream.h>
#include <pybind11/numpy.h>
#include <pybind11/operators.h>
#include <pybind11/pybind11.h>
#include <pybind11/stl.h>
#include <pybind11/stl_bind.h>

namespace py = pybind11;


namespace docstrings
{
constexpr auto _VariableAddAttribute = R"(
Adds an attribute to the variable. Raises an exception if the attribute already exists.

Parameters
----------
name: str
    attribute name
values: Union[str, List[Union[str, int, float, datetime, timedelta]]]
    attribute values

Returns
-------
Attribute
    The created attribute

Raises
------
ValueError
    If the attribute already exists

)";

constexpr auto _CDFAddAttribute = R"(
Adds a global attribute to the CDF. Raises an exception if the attribute already exists.

Parameters
----------
name: str
    attribute name
values: Union[str, List[Union[str, int, float, datetime, timedelta]]]
    attribute values

Returns
-------
Attribute
    The created attribute

Raises
------
ValueError
    If the attribute already exists

)";
}

using py_cdf_attr_data_t = std::variant<std::monostate, std::string, no_init_vector<char>,
    no_init_vector<uint8_t>, no_init_vector<uint16_t>, no_init_vector<uint32_t>,
    no_init_vector<int8_t>, no_init_vector<int16_t>, no_init_vector<int32_t>,
    no_init_vector<int64_t>, no_init_vector<float>, no_init_vector<double>,
    no_init_vector<tt2000_t>, no_init_vector<epoch>, no_init_vector<epoch16>>;

using string_or_buffer_t = std::variant<std::string, std::vector<tt2000_t>, std::vector<epoch>,
    std::vector<epoch16>, py::buffer>;

template <typename... Ts>
auto visit(const py_cdf_attr_data_t& data, Ts... lambdas)
{
    return std::visit(helpers::Visitor { lambdas... }, data);
}

template <typename... Ts>
auto visit(py_cdf_attr_data_t& data, Ts... lambdas)
{
    return std::visit(helpers::Visitor { lambdas... }, data);
}

template <typename... Ts>
auto visit(const string_or_buffer_t& data, Ts... lambdas)
{
    return std::visit(helpers::Visitor { lambdas... }, data);
}

template <typename... Ts>
auto visit(string_or_buffer_t& data, Ts... lambdas)
{
    return std::visit(helpers::Visitor { lambdas... }, data);
}

[[nodiscard]] inline py_cdf_attr_data_t to_py_cdf_data(const cdf::data_t& data)
{
    using enum cdf::CDF_Types;
    switch (data.type())
    {
        case CDF_BYTE:
        case CDF_INT1:
            return data.get<int8_t>();
        case CDF_UINT1:
            return data.get<uint8_t>();
        case CDF_INT2:
            return data.get<int16_t>();
        case CDF_INT4:
            return data.get<int32_t>();
        case CDF_INT8:
            return data.get<int64_t>();
        case CDF_UINT2:
            return data.get<uint16_t>();
        case CDF_UINT4:
            return data.get<uint32_t>();
        case CDF_DOUBLE:
        case CDF_REAL8:
            return data.get<double>();
        case CDF_FLOAT:
        case CDF_REAL4:
            return data.get<float>();
        case CDF_EPOCH:
            return data.get<epoch>();
        case CDF_EPOCH16:
            return data.get<epoch16>();
        case CDF_TIME_TT2000:
            return data.get<tt2000_t>();
        case CDF_UCHAR:
        {
            auto v = data.get<cdf::CDF_Types::CDF_UCHAR>();
            return std::string(reinterpret_cast<const char*>(v.data()), std::size(v));
        }
        case CDF_CHAR:
        {
            auto v = data.get<char>();
            return std::string(v.data(), std::size(v));
        }
        default:
            throw std::runtime_error { fmt::format("Unsupported CDF type {} ({})",
                cdf_type_str(data.type()), static_cast<int>(data.type())) };
    }
    return {};
}

[[nodiscard]] inline bool is_text(CDF_Types type)
{
    return type == CDF_Types::CDF_CHAR or type == CDF_Types::CDF_UCHAR;
}

// bytes rather than a Latin-1 str for text that isn't UTF-8: set back, that str would be written
// as UTF-8, which is longer than the pad value.
[[nodiscard]] inline py::object to_py_pad_value(const cdf::data_t& pad)
{
    if (is_text(pad.type()) and not cdf::is_valid_utf8(pad.bytes_ptr(), pad.bytes()))
        return py::bytes(pad.bytes_ptr(), pad.bytes());
    return py::cast(to_py_cdf_data(pad));
}

template <CDF_Types data_type>
[[nodiscard]] data_t text_to_data_t(const std::string& text)
{
    using char_t = from_cdf_type_t<data_type>;
    if (text.empty())
        return { no_init_vector<char_t> { { 0 } }, data_type };
    return { no_init_vector<char_t>(std::cbegin(text), std::cend(text)), data_type };
}

data_t to_attr_data_entry(const std::string& values, CDF_Types data_type)
{
    switch (data_type)
    {
        case CDF_Types::CDF_CHAR:
            return text_to_data_t<CDF_Types::CDF_CHAR>(values);
        case CDF_Types::CDF_UCHAR:
            return text_to_data_t<CDF_Types::CDF_UCHAR>(values);
        default:
            throw std::invalid_argument { fmt::format(
                "Cannot store string value as {}; expected CDF_CHAR or CDF_UCHAR",
                cdf_type_str(data_type)) };
    }
}

// CDF times are records, holding the number of one numeric type.
[[nodiscard]] inline bool holds_times_made_of(const py::array& values, CDF_Types data_type)
{
    switch (data_type)
    {
        case CDF_Types::CDF_INT8:
            return holds<tt2000_t>(values);
        case CDF_Types::CDF_DOUBLE:
        case CDF_Types::CDF_REAL8:
            return holds<epoch>(values);
        default:
            return false;
    }
}

// Text, complex numbers, objects and other records would be stored as their raw bytes.
inline void check_holds_numbers(const py::array& values, CDF_Types data_type)
{
    if (std::string_view { "biuf" }.find(values.dtype().kind()) == std::string_view::npos
        and not holds_times_made_of(values, data_type))
        throw std::invalid_argument { fmt::format("{} values must be numbers, got dtype '{}'",
            cdf_type_str(data_type), std::string(py::str(values.dtype()))) };
}

template <CDF_Types data_type>
data_t _time_to_data_t(const py::array& array)
{
    using T = from_cdf_type_t<data_type>;
    if (array.ndim() != 1)
        throw std::invalid_argument { fmt::format(
            "Attribute time values must be 1-D, got ndim={}", array.ndim()) };
    no_init_vector<T> values(array.size());
    if (to_cdf_time_t(array, values.data()))
        return data_t { std::move(values) };
    const auto kind = array.dtype().kind();
    if ((kind != 'i' and kind != 'u') or array.itemsize() != sizeof(uint64_t))
        throw std::invalid_argument { fmt::format(
            "{} values can't be made from dtype '{}': give datetime, numpy.datetime64 or CDF time "
            "values, or 64-bit integers for nanoseconds since 1970",
            cdf_type_str(data_type), std::string(py::str(array.dtype()))) };
    const auto* ns_since_1970 = static_cast<const uint64_t*>(array.data());
    std::transform(ns_since_1970, ns_since_1970 + array.size(), std::begin(values),
        [](const uint64_t& value)
        {
            return to_cdf_time<T>(std::chrono::high_resolution_clock::time_point {
                std::chrono::nanoseconds { value } });
        });
    return data_t { std::move(values) };
}

template <typename T>
data_t time_to_data_t(const std::vector<T>& values)
{
    return data_t { no_init_vector<T>(std::cbegin(values), std::cend(values)) };
}

template <CDF_Types data_type>
data_t _numeric_to_data_t(const py::array& array)
{
    check_holds_numbers(array, data_type);
    py::buffer_info info = array.request();
    if (info.ndim != 1)
        throw std::invalid_argument { fmt::format(
            "Attribute numeric values must be 1-D, got ndim={}", info.ndim) };
    using T = from_cdf_type_t<data_type>;
    if (info.itemsize != static_cast<ssize_t>(sizeof(T)))
        throw std::invalid_argument { fmt::format(
            "Buffer itemsize mismatch for {}: expected {} bytes, got {}", cdf_type_str(data_type),
            sizeof(T), info.itemsize) };
    no_init_vector<T> values(info.size);
    std::memcpy(values.data(), info.ptr, info.size * sizeof(T));
    return data_t { std::move(values), data_type };
}

template <CDF_Types data_type>
data_t to_attr_data_entry(const py::array& array)
{
    if constexpr (data_type == cdf::CDF_Types::CDF_EPOCH or data_type == cdf::CDF_Types::CDF_EPOCH16
        or data_type == cdf::CDF_Types::CDF_TIME_TT2000)
    {
        return _time_to_data_t<data_type>(array);
    }
    else
    {
        return _numeric_to_data_t<data_type>(array);
    }
}

data_t to_attr_data_entry(const py::buffer& input, CDF_Types data_type)
{
    using enum CDF_Types;
    const auto array = py::array::ensure(input);
    if (not array)
        throw std::invalid_argument { "Attribute values must be array-like" };
    const py::array buffer = _details::c_contiguous(array);
    switch (data_type)
    {
        case CDF_INT1:
            return to_attr_data_entry<CDF_INT1>(buffer);
        case CDF_BYTE:
            return to_attr_data_entry<CDF_BYTE>(buffer);
        case CDF_INT2:
            return to_attr_data_entry<CDF_INT2>(buffer);
        case CDF_INT4:
            return to_attr_data_entry<CDF_INT4>(buffer);
        case CDF_INT8:
            return to_attr_data_entry<CDF_INT8>(buffer);
        case CDF_UINT1:
            return to_attr_data_entry<CDF_UINT1>(buffer);
        case CDF_UINT2:
            return to_attr_data_entry<CDF_UINT2>(buffer);
        case CDF_UINT4:
            return to_attr_data_entry<CDF_UINT4>(buffer);
        case CDF_FLOAT:
            return to_attr_data_entry<CDF_FLOAT>(buffer);
        case CDF_REAL4:
            return to_attr_data_entry<CDF_REAL4>(buffer);
        case CDF_DOUBLE:
            return to_attr_data_entry<CDF_DOUBLE>(buffer);
        case CDF_REAL8:
            return to_attr_data_entry<CDF_REAL8>(buffer);
        case CDF_EPOCH:
            return to_attr_data_entry<CDF_EPOCH>(buffer);
        case CDF_EPOCH16:
            return to_attr_data_entry<CDF_EPOCH16>(buffer);
        case CDF_TIME_TT2000:
            return to_attr_data_entry<CDF_TIME_TT2000>(buffer);
        default:
            throw std::invalid_argument { fmt::format(
                "Unsupported CDF type {} ({}) for buffer attribute", cdf_type_str(data_type),
                static_cast<int>(data_type)) };
    }
}

data_t to_attr_data_entry(const string_or_buffer_t& value, CDF_Types data_type)
{
    auto entry = visit(
        value,
        [data_type](const py::buffer& buffer) { return to_attr_data_entry(buffer, data_type); },
        [](const std::vector<tt2000_t>& values) { return time_to_data_t<tt2000_t>(values); },
        [](const std::vector<epoch>& values) { return time_to_data_t<epoch>(values); },
        [](const std::vector<epoch16>& values) { return time_to_data_t<epoch16>(values); },
        [data_type](const std::string& values) { return to_attr_data_entry(values, data_type); });
    // NASA's CDF library refuses empty entries (BAD_NUM_ELEMS) and reads a file holding one as
    // corrupted. Empty text entries are left as they were.
    if (std::size(entry) == 0 and entry.type() != CDF_Types::CDF_CHAR
        and entry.type() != CDF_Types::CDF_UCHAR)
        throw std::invalid_argument { "An attribute entry needs at least one value: NASA's CDF "
                                      "library refuses empty ones, and can't read files holding "
                                      "them" };
    return entry;
}

Attribute::attr_data_t to_attr_data_entries(
    const std::vector<string_or_buffer_t>& values, const std::vector<CDF_Types>& cdf_types)
{
    Attribute::attr_data_t attr_values {};
    std::transform(std::cbegin(values), std::cend(values), std::cbegin(cdf_types),
        std::back_inserter(attr_values),
        static_cast<data_t (*)(const string_or_buffer_t&, CDF_Types)>(to_attr_data_entry));
    return attr_values;
}

[[nodiscard]] Attribute& add_attribute(CDF& cdf, const std::string& name,
    const std::vector<string_or_buffer_t>& values, const std::vector<CDF_Types>& cdf_types)
{
    auto [it, success]
        = cdf.attributes.emplace(name, name, to_attr_data_entries(values, cdf_types));
    if (success)
    {
        Attribute& attr = it->second;
        return attr;
    }
    else
    {
        throw std::invalid_argument { fmt::format("Global attribute '{}' already exists", name) };
    }
}

[[nodiscard]] VariableAttribute& add_attribute(
    Variable& var, const std::string& name, const string_or_buffer_t& values, CDF_Types cdf_types)
{
    auto [it, success] = var.attributes.emplace(
        name, name, VariableAttribute::attr_data_t { to_attr_data_entry(values, cdf_types) });
    if (success)
    {
        VariableAttribute& attr = it->second;
        return attr;
    }
    else
    {
        throw std::invalid_argument { fmt::format("Variable attribute '{}' already exists", name) };
    }
}

void set_vattr_value(VariableAttribute& attr, const string_or_buffer_t& value, CDF_Types cdf_type)
{
    attr = to_attr_data_entry(value, cdf_type);
}

void set_attr_values(Attribute& attr, const std::vector<string_or_buffer_t>& values,
    const std::vector<CDF_Types>& cdf_types)
{
    attr = to_attr_data_entries(values, cdf_types);
}

template <typename T>
void def_attribute_wrapper(T& mod)
{
    py::class_<Attribute>(mod, "Attribute")
        .def_property_readonly("name", [](Attribute& attr) { return attr.name; })
        .def(py::self == py::self)
        .def(py::self != py::self)
        .def("__repr__", __repr__<Attribute>)
        .def("_set_values", set_attr_values, py::arg("values").noconvert(), py::arg("data_type"))
        .def(
            "_set_values", [](Attribute& att, const Attribute& source) { att.set_data(source); },
            py::arg("source"))
        .def(
            "__getitem__",
            [](Attribute& att, std::size_t index) -> py_cdf_attr_data_t
            {
                if (index >= att.size())
                    throw std::out_of_range(fmt::format(
                        "Attribute index {} out of range for attribute '{}' with {} entries", index,
                        att.name, att.size()));
                return to_py_cdf_data(att[index]);
            },
            py::return_value_policy::copy)
        .def("__len__", [](const Attribute& att) { return att.size(); })
        // Without __iter__, list(attribute) calls __getitem__ until it throws: one C++ exception
        // per attribute, and unwinding one costs tens of microseconds on macOS.
        .def("__iter__",
            [](Attribute& att)
            {
                py::list values(att.size());
                for (std::size_t index = 0; index < att.size(); ++index)
                    values[index] = py::cast(to_py_cdf_data(att[index]));
                return py::iter(values);
            })
        .def("type",
            [](Attribute& att, std::size_t index)
            {
                if (index >= att.size())
                    throw std::out_of_range(fmt::format(
                        "Attribute index {} out of range for attribute '{}' with {} entries", index,
                        att.name, att.size()));
                return att[index].type();
            });

    py::class_<VariableAttribute>(mod, "VariableAttribute")
        .def_property_readonly("name", [](VariableAttribute& attr) { return attr.name; })
        .def(py::self == py::self)
        .def(py::self != py::self)
        .def("__repr__", __repr__<VariableAttribute>)
        .def("_set_value", set_vattr_value, py::arg("value").noconvert(), py::arg("data_type"))
        .def(
            "_set_value", [](VariableAttribute& att, const VariableAttribute& source)
            { att.set_data(source); }, py::arg("source"))
        .def(
            "__getitem__",
            [](VariableAttribute& att, std::size_t index) -> py_cdf_attr_data_t
            {
                if (index != 0)
                    throw std::out_of_range(
                        fmt::format("VariableAttribute '{}' index {} out of range (has exactly 1 "
                                    "entry, use .value instead)",
                            att.name, index));
                return to_py_cdf_data(*att);
            },
            py::return_value_policy::copy)
        .def("__len__", [](const VariableAttribute&) { return 1; })
        .def("__iter__",
            [](VariableAttribute& att)
            {
                py::list values(1);
                values[0] = py::cast(to_py_cdf_data(*att));
                return py::iter(values);
            })
        .def_property_readonly("value",
            [](VariableAttribute& att) -> py_cdf_attr_data_t { return to_py_cdf_data(*att); })
        .def("type", [](VariableAttribute& att) { return att.type(); });
}
