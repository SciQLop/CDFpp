/*------------------------------------------------------------------------------
-- The MIT License (MIT)
--
-- Copyright © 2026, Laboratory of Plasma Physics- CNRS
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
#include "cdfpp/attribute.hpp"
#include "cdfpp/cdf-data.hpp"
#include "cdfpp/cdf-file.hpp"
#include "cdfpp/variable.hpp"
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <fmt/core.h>
#include <list>
#include <string>
#include <string_view>
#include <vector>

// CDF text must be UTF-8. Some old files hold Latin-1 anyway: loading accepts them, saving writes
// UTF-8 only. Pad values are the exception, written as they are: the ones that aren't UTF-8 are
// filler bytes rather than text, and converting them would lengthen every string of the variable.
namespace cdf::io::saving
{

// Most text is ASCII, and this reads it 8 bytes at a time.
[[nodiscard]] inline bool is_ascii(std::string_view text) noexcept
{
    constexpr uint64_t high_bits = 0x8080808080808080ULL;
    std::size_t i = 0;
    for (; i + sizeof(uint64_t) <= std::size(text); i += sizeof(uint64_t))
    {
        uint64_t word;
        std::memcpy(&word, text.data() + i, sizeof(word));
        if (word & high_bits)
            return false;
    }
    return std::all_of(std::cbegin(text) + static_cast<std::ptrdiff_t>(i), std::cend(text),
        [](char c) { return static_cast<unsigned char>(c) < 0x80; });
}

[[nodiscard]] inline bool is_utf8(std::string_view text) noexcept
{
    return is_ascii(text) or is_valid_utf8(text.data(), std::size(text));
}

[[nodiscard]] inline bool is_utf8(const data_t& entry)
{
    return not is_string(entry.type()) or is_utf8(std::string_view { entry.bytes_ptr(), entry.bytes() });
}

[[nodiscard]] inline bool is_utf8(const VariableAttribute& attribute)
{
    return is_utf8(*attribute);
}

[[nodiscard]] inline bool is_utf8(const Attribute& attribute)
{
    return std::all_of(std::cbegin(attribute), std::cend(attribute),
        [](const data_t& entry) { return is_utf8(entry); });
}

[[nodiscard]] inline data_t text_data(std::string_view text, CDF_Types type)
{
    data_t data = new_data_container(std::size(text), type);
    std::copy(std::cbegin(text), std::cend(text), data.bytes_ptr());
    return data;
}

[[nodiscard]] inline data_t to_utf8(const data_t& entry)
{
    if (is_utf8(entry))
        return entry;
    return text_data(ensure_utf8<std::string>(entry.bytes_ptr(), entry.bytes()), entry.type());
}

[[nodiscard]] inline VariableAttribute to_utf8(const VariableAttribute& attribute)
{
    return { attribute.name, to_utf8(*attribute) };
}

[[nodiscard]] inline Attribute to_utf8(const Attribute& attribute)
{
    Attribute::attr_data_t entries;
    for (const auto& entry : attribute)
        entries.push_back(to_utf8(entry));
    return { attribute.name, std::move(entries) };
}

// The strings of a text variable, all of the same length, in the records a file stores.
struct fixed_strings
{
    std::string_view text;
    std::size_t length;
    std::size_t per_record;
    std::vector<record_range> stored;

    explicit fixed_strings(const Variable& variable)
            : text { variable.bytes_ptr(), variable.bytes() }
            , length { variable.shape().back() }
            , per_record { std::size(text) / length / variable.len() }
            , stored { variable.stored_records() }
    {
    }

    [[nodiscard]] std::size_t size() const noexcept { return std::size(text) / length; }

    [[nodiscard]] std::string_view operator[](std::size_t index) const
    {
        return text.substr(index * length, length);
    }

    // False as soon as `check` is, for the index of a string.
    template <typename check_t>
    bool all_stored(check_t&& check) const
    {
        for (const auto& [first, last] : stored)
            for (auto i = first * per_record; i < (last + 1) * per_record; ++i)
                if (not check(i))
                    return false;
        return true;
    }
};

[[nodiscard]] inline bool is_utf8(const Variable& variable)
{
    if (not is_string(variable.type()) or variable.bytes() == 0
        or is_ascii({ variable.bytes_ptr(), variable.bytes() }))
        return true;
    const fixed_strings strings { variable };
    return strings.all_stored([&](std::size_t i) { return is_utf8(strings[i]); });
}

[[nodiscard]] inline std::string without_padding(std::string_view text)
{
    const auto last = text.find_last_not_of(std::string_view { " \0", 2 });
    return std::string { text.substr(0, last == std::string_view::npos ? 0 : last + 1) };
}

// Converted text takes the room of the string's padding first, so most strings keep their length.
[[nodiscard]] inline std::string to_utf8_without_padding(std::string_view text)
{
    const auto content = without_padding(text);
    return ensure_utf8<std::string>(content.data(), std::size(content));
}

[[nodiscard]] inline char padding_of(std::string_view text) noexcept
{
    return text.ends_with(' ') ? ' ' : '\0';
}

[[nodiscard]] inline std::string padded(std::string text, std::size_t length, char padding)
{
    text.resize(length, padding);
    return text;
}

[[nodiscard]] inline std::size_t utf8_length(const fixed_strings& strings)
{
    auto length = strings.length;
    strings.all_stored(
        [&](std::size_t i)
        {
            if (not is_utf8(strings[i]))
                length = std::max(length, std::size(to_utf8_without_padding(strings[i])));
            return true;
        });
    return length;
}

[[nodiscard]] inline std::string to_utf8(const fixed_strings& strings, std::size_t length)
{
    std::string converted(strings.size() * length, '\0');
    const auto put = [&](std::size_t i, std::string_view text)
    { std::copy(std::cbegin(text), std::cend(text), converted.data() + i * length); };
    for (std::size_t i = 0; i < strings.size(); ++i)
        put(i, padded(std::string { strings[i] }, length, padding_of(strings[i])));
    strings.all_stored(
        [&](std::size_t i)
        {
            if (not is_utf8(strings[i]))
                put(i, padded(to_utf8_without_padding(strings[i]), length, padding_of(strings[i])));
            return true;
        });
    return converted;
}

[[nodiscard]] inline data_t lengthened(const data_t& entry, std::size_t length)
{
    const std::string text { entry.bytes_ptr(), entry.bytes() };
    return text_data(padded(text, length, padding_of(text)), entry.type());
}

// Without its attributes: saving converts each of them on its own.
[[nodiscard]] inline Variable to_utf8(const Variable& variable)
{
    const fixed_strings strings { variable };
    const auto length = utf8_length(strings);
    auto shape = variable.shape();
    shape.back() = static_cast<uint32_t>(length);
    Variable converted { variable.name(), variable.number(),
        text_data(to_utf8(strings, length), variable.type()), std::move(shape), cdf_majority::row,
        variable.is_nrv(), variable.compression_type(), variable.is_zvariable() };
    converted.set_compression_level(variable.compression_level());
    converted.set_sparse_records(variable.sparse_records());
    converted.set_stored_records(strings.stored);
    converted.set_pad_value(variable.pad_value());
    if (const auto& pad = variable.pad_value(); pad and pad->bytes() == strings.length)
        converted.set_pad_value(lengthened(*pad, length));
    return converted;
}

// What saving writes for `original`: itself, or a UTF-8 copy kept in `converted`.
template <typename T>
[[nodiscard]] const T& in_utf8(const T& original, std::list<T>& converted)
{
    return is_utf8(original) ? original : converted.emplace_back(to_utf8(original));
}

[[nodiscard]] inline bool is_fill_value_of(
    const VariableAttribute& attribute, const Variable& variable)
{
    return attribute.name == "FILLVAL" and is_string((*attribute).type())
        and is_string(variable.type()) and not std::empty(variable.shape())
        and (*attribute).bytes() == variable.shape().back();
}

// Readers ignore a FILLVAL that isn't as long as the strings of its variable, so it follows the
// length they have in `saved`, what saving writes for `variable`.
[[nodiscard]] inline const VariableAttribute& in_utf8(const VariableAttribute& original,
    const Variable& variable, const Variable& saved, std::list<VariableAttribute>& converted)
{
    const auto& attribute = in_utf8(original, converted);
    if (not is_fill_value_of(original, variable)
        or (*attribute).bytes() >= saved.shape().back())
        return attribute;
    return converted.emplace_back(
        VariableAttribute { original.name, lengthened(*attribute, saved.shape().back()) });
}

} // namespace cdf::io::saving

namespace cdf::io
{

// What save() is about to convert to UTF-8, described for a human. Reads the values of the text
// variables.
[[nodiscard]] inline std::vector<std::string> text_not_utf8(const CDF& cdf)
{
    std::vector<std::string> found;
    for (const auto& [name, attribute] : cdf.attributes)
        if (not saving::is_utf8(attribute))
            found.push_back(fmt::format("global attribute '{}'", name));
    for (const auto& [name, variable] : cdf.variables)
    {
        if (not saving::is_utf8(variable))
            found.push_back(fmt::format("variable '{}'", name));
        for (const auto& [attribute_name, attribute] : variable.attributes)
            if (not saving::is_utf8(attribute))
                found.push_back(
                    fmt::format("attribute '{}' of variable '{}'", attribute_name, name));
    }
    return found;
}

} // namespace cdf::io
