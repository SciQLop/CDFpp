// Damaged files must give an error, or the values that can still be read: never a crash, an
// endless loop, or memory the file doesn't hold. Run with the sanitizers to catch the last one.
#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <functional>
#include <iterator>
#include <new>
#include <optional>
#include <random>
#include <string>
#include <vector>

#include <catch2/catch_all.hpp>
#include <catch2/catch_test_macros.hpp>

#include "cdfpp/cdf-io/cdf-io.hpp"
#include "cdfpp/cdf-io/debug/record_stream.hpp"
#include "tests_config.hpp"

namespace
{
std::atomic<std::size_t> biggest_allocation = 0;
}

// All the forms that end in the deletes below are replaced: the sanitizers check that they match.
void* operator new(std::size_t size, const std::nothrow_t&) noexcept
{
    biggest_allocation = std::max(biggest_allocation.load(), size);
    return std::malloc(size ? size : 1);
}

void* operator new(std::size_t size)
{
    if (void* const memory = operator new(size, std::nothrow))
        return memory;
    throw std::bad_alloc {};
}

void operator delete(void* memory) noexcept
{
    std::free(memory);
}

void operator delete(void* memory, std::size_t) noexcept
{
    std::free(memory);
}

void operator delete(void* memory, const std::nothrow_t&) noexcept
{
    std::free(memory);
}

namespace
{
using bytes_t = std::vector<char>;
using enum cdf::cdf_record_type;

// Offsets of the fields these tests damage, in version 3 records.
namespace field
{
    constexpr std::size_t record_size = 0;
    constexpr std::size_t next = 12; // ADRnext, AEDRnext, VDRnext and VXRnext
    namespace CDR
    {
        constexpr std::size_t GDRoffset = 12;
    }
    namespace GDR
    {
        constexpr std::size_t NzVars = 60;
    }
    namespace AEDR
    {
        constexpr std::size_t NumElements = 32;
    }
    namespace VDR
    {
        constexpr std::size_t DataType = 20;
        constexpr std::size_t MaxRec = 24;
        constexpr std::size_t VXRhead = 28;
        constexpr std::size_t NumElems = 64;
        constexpr std::size_t zNumDims = 340;
        constexpr std::size_t zDimSizes = 344;
    }
    namespace VXR
    {
        constexpr std::size_t Nentries = 20;
        constexpr std::size_t NusedEntries = 24;
        constexpr std::size_t First = 28;
        constexpr std::size_t last(std::size_t entries) { return First + 4 * entries; }
        constexpr std::size_t offset(std::size_t entries) { return First + 8 * entries; }
    }
    namespace CVVR
    {
        constexpr std::size_t cSize = 16;
        constexpr std::size_t data = 24;
    }
    namespace CCR
    {
        constexpr std::size_t CPRoffset = 12;
        constexpr std::size_t uSize = 20;
        constexpr std::size_t data = 32;
    }
}

constexpr std::size_t CDR_offset = 8;
constexpr std::size_t CCR_offset = 8;

bytes_t resource(const std::string& name)
{
    std::ifstream file { std::string { DATA_PATH } + "/" + name, std::ios::binary };
    return { std::istreambuf_iterator<char> { file }, std::istreambuf_iterator<char> {} };
}

struct record_place
{
    cdf::cdf_record_type type;
    std::size_t offset;
    std::size_t size;
};

std::vector<record_place> records_of(const bytes_t& file)
{
    std::vector<record_place> records;
    cdf::io::debug::for_each_record(cdf::io::buffers::make_shared_array_adapter(file),
        [&](std::size_t offset, const auto& record)
        {
            if constexpr (requires { record.header; })
                records.push_back({ record.header.record_type, offset,
                    static_cast<std::size_t>(record.header.record_size) });
        });
    return records;
}

std::size_t offset_of(const bytes_t& file, cdf::cdf_record_type type)
{
    const auto records = records_of(file);
    const auto found = std::ranges::find(records, type, &record_place::type);
    REQUIRE(found != std::cend(records));
    return found->offset;
}

template <typename T>
T get(const bytes_t& file, std::size_t offset)
{
    return cdf::endianness::decode<cdf::endianness::big_endian_t, T>(file.data() + offset);
}

template <typename T>
bytes_t with(bytes_t file, std::size_t offset, T value)
{
    REQUIRE(offset + sizeof(T) <= std::size(file));
    cdf::endianness::decode_v<cdf::endianness::big_endian_t>(&value, 1);
    std::memcpy(file.data() + offset, &value, sizeof(T));
    return file;
}

// Reads all a file holds. A damaged file can declare any number of records: as many are legal, all
// virtual, so variables too big for a test are left out.
void read_everything(const bytes_t& file)
{
    constexpr std::size_t too_big = 1 << 22;
    // An exact copy: the sanitizers then see any read past its end.
    const auto cdf = cdf::io::load(file, true, true);
    if (!cdf)
        return;
    for (const auto& [name, variable] : cdf->variables)
    {
        (void)variable.is_contiguous();
        (void)variable.stored_records();
        if (variable.bytes() <= too_big)
            variable.load_values();
    }
}

bool gives_an_error(const bytes_t& file)
{
    try
    {
        read_everything(file);
        return false;
    }
    catch (const std::exception&)
    {
        return true;
    }
}

no_init_vector<double> ramp(std::size_t size)
{
    no_init_vector<double> values(size);
    for (std::size_t i = 0; i < size; ++i)
        values[i] = static_cast<double>(i);
    return values;
}

// One variable of 10 records of 4 doubles, one variable attribute and two global attributes.
bytes_t small_file(cdf::cdf_compression_type variable_compression
    = cdf::cdf_compression_type::no_compression,
    cdf::cdf_compression_type file_compression = cdf::cdf_compression_type::no_compression)
{
    cdf::CDF cdf;
    cdf.compression = file_compression;
    cdf.attributes.emplace("first",
        cdf::Attribute { "first", { cdf::data_t { ramp(3), cdf::CDF_Types::CDF_DOUBLE } } });
    cdf.attributes.emplace("second",
        cdf::Attribute { "second", { cdf::data_t { ramp(3), cdf::CDF_Types::CDF_DOUBLE } } });
    cdf::Variable variable { "variable", 0,
        cdf::data_t { ramp(40), cdf::CDF_Types::CDF_DOUBLE }, { 10, 4 } };
    variable.set_compression_type(variable_compression);
    variable.attributes.emplace("units",
        cdf::VariableAttribute { "units", cdf::data_t { ramp(1), cdf::CDF_Types::CDF_DOUBLE } });
    cdf::add_variable(cdf, "variable", std::move(variable));
    const auto saved = cdf::io::save(cdf);
    return { std::cbegin(saved), std::cend(saved) };
}
}

TEST_CASE("The files these tests damage are readable", "[damaged]")
{
    using enum cdf::cdf_compression_type;
    for (const auto variables : { no_compression, gzip_compression, rle_compression })
        for (const auto file : { no_compression, gzip_compression, rle_compression })
            REQUIRE_NOTHROW(read_everything(small_file(variables, file)));
}

TEST_CASE("Files too short for a CDF are not CDF files", "[damaged]")
{
    const auto file = small_file();
    for (std::size_t size = 0; size < 8; ++size)
        REQUIRE(!cdf::io::load(bytes_t(std::cbegin(file), std::cbegin(file) + size)));
}

TEST_CASE("A record outside the file gives an error", "[damaged]")
{
    const auto file = small_file();
    const std::uint64_t file_size = std::size(file);
    for (const std::uint64_t offset : { file_size - 4, file_size, file_size + 1,
             std::uint64_t { 1 } << 40, ~std::uint64_t { 0 } - 4, ~std::uint64_t { 0 } })
    {
        CAPTURE(offset);
        REQUIRE(gives_an_error(with(file, CDR_offset + field::CDR::GDRoffset, offset)));
        REQUIRE(gives_an_error(with(file, offset_of(file, ADR) + field::next, offset)));
        REQUIRE(gives_an_error(with(file, offset_of(file, zVDR) + field::next, offset)));
        REQUIRE(gives_an_error(with(file, offset_of(file, zVDR) + field::VDR::VXRhead, offset)));
        REQUIRE(gives_an_error(with(file, offset_of(file, VXR) + field::next, offset)));
    }
}

TEST_CASE("A record size that can't be true gives an error", "[damaged]")
{
    const auto file = small_file();
    for (const auto type : { CDR, GDR, ADR, AgrEDR, AzEDR, zVDR, VXR, VVR })
        for (const std::uint64_t size : { std::uint64_t { 0 }, std::uint64_t { 11 },
                 std::uint64_t { 1 } << 40, ~std::uint64_t { 0 } })
        {
            CAPTURE(static_cast<int>(type), size);
            REQUIRE(gives_an_error(with(file, offset_of(file, type) + field::record_size, size)));
        }
}

TEST_CASE("Records linked in a loop give an error", "[damaged]")
{
    const auto file = small_file();
    for (const auto type : { ADR, AgrEDR, AzEDR, zVDR, VXR })
    {
        CAPTURE(static_cast<int>(type));
        const auto offset = offset_of(file, type);
        REQUIRE(gives_an_error(with<std::uint64_t>(file, offset + field::next, offset)));
    }
    SECTION("through another record")
    {
        const auto first = offset_of(file, ADR);
        const auto second = get<std::uint64_t>(file, first + field::next);
        REQUIRE(gives_an_error(with<std::uint64_t>(file, second + field::next, first)));
    }
    SECTION("an index inside itself")
    {
        const auto index = offset_of(file, VXR);
        const auto entries = get<std::uint32_t>(file, index + field::VXR::Nentries);
        REQUIRE(gives_an_error(
            with<std::uint64_t>(file, index + field::VXR::offset(entries), index)));
    }
}

TEST_CASE("Index entries that can't be true give an error", "[damaged]")
{
    using enum cdf::cdf_compression_type;
    for (const auto compression : { no_compression, gzip_compression })
    {
        const auto file = small_file(compression);
        const auto index = offset_of(file, VXR);
        const auto entries = get<std::uint32_t>(file, index + field::VXR::Nentries);
        const auto damaged = [&](std::size_t at, std::int32_t value)
        {
            CAPTURE(at, value);
            REQUIRE(gives_an_error(with(file, index + at, value)));
        };
        for (const std::int32_t count : { static_cast<std::int32_t>(entries + 1), 1'000'000, -1 })
            damaged(field::VXR::NusedEntries, count);
        for (const std::int32_t count : { 0, 1'000'000, 0x7fffffff, -1 })
            damaged(field::VXR::Nentries, count);
        for (const std::int32_t record : { -1, -0x7fffffff - 1, 10, 0x7fffffff })
            damaged(field::VXR::First, record);
        damaged(field::VXR::last(entries), -1);
    }
}

TEST_CASE("Values shorter than their index declares give an error", "[damaged]")
{
    SECTION("uncompressed")
    {
        const auto file = small_file();
        const auto values = offset_of(file, VVR);
        const auto size = get<std::uint64_t>(file, values + field::record_size);
        REQUIRE(gives_an_error(with(file, values + field::record_size, size - 8)));
    }
    SECTION("compressed")
    {
        using enum cdf::cdf_compression_type;
        for (const auto compression : { gzip_compression, rle_compression })
        {
            const auto file = small_file(compression);
            const auto values = offset_of(file, CVVR);
            const auto size = get<std::uint64_t>(file, values + field::CVVR::cSize);
            for (const std::uint64_t damaged_size :
                { std::uint64_t { 0 }, size / 2, size + 1000, ~std::uint64_t { 0 } })
            {
                CAPTURE(static_cast<int>(compression), damaged_size);
                REQUIRE(
                    gives_an_error(with(file, values + field::CVVR::cSize, damaged_size)));
            }
        }
        const auto file = small_file(gzip_compression);
        const auto data = offset_of(file, CVVR) + field::CVVR::data;
        REQUIRE(gives_an_error(with<std::uint32_t>(file, data + 12, 0xdeadbeef)));
    }
}

TEST_CASE("Opening a file doesn't allocate the text it declares", "[damaged]")
{
    const auto file = small_file();
    const auto vdr = offset_of(file, zVDR);
    auto text = with(file, vdr + field::VDR::DataType,
        static_cast<std::int32_t>(cdf::CDF_Types::CDF_CHAR));
    text = with<std::int32_t>(text, vdr + field::VDR::NumElems, 0x7fffffff);
    for (const std::int32_t last_record : { -1, 0 })
    {
        CAPTURE(last_record);
        const auto damaged = with(text, vdr + field::VDR::MaxRec, last_record);
        biggest_allocation = 0;
        const auto cdf = cdf::io::load(damaged, true, true);
        const std::size_t biggest = biggest_allocation;
        REQUIRE(cdf.has_value());
        REQUIRE(biggest < 1'000'000);
    }
}

TEST_CASE("Blocks can hold more records than the variable has", "[damaged]")
{
    using enum cdf::cdf_compression_type;
    for (const auto compression : { no_compression, gzip_compression, rle_compression })
    {
        CAPTURE(static_cast<int>(compression));
        const auto file = small_file(compression);
        for (const std::int32_t last_record : { 0, 4, 8 })
        {
            CAPTURE(last_record);
            const auto cdf = cdf::io::load(
                with(file, offset_of(file, zVDR) + field::VDR::MaxRec, last_record));
            REQUIRE(cdf.has_value());
            REQUIRE(cdf->variables["variable"].get<double>() == ramp(4 * (last_record + 1)));
        }
    }
}

TEST_CASE("Counts and dimensions that can't be true give an error", "[damaged]")
{
    const auto file = small_file();
    const auto GDR_offset = offset_of(file, GDR);
    const auto variable = offset_of(file, zVDR);
    for (const std::int32_t count : { -1, 0x7fffffff })
    {
        CAPTURE(count);
        REQUIRE(gives_an_error(with(file, GDR_offset + field::GDR::NzVars, count)));
        REQUIRE(gives_an_error(with(file, variable + field::VDR::zNumDims, count)));
        REQUIRE(gives_an_error(
            with(file, offset_of(file, AgrEDR) + field::AEDR::NumElements, count)));
    }
    REQUIRE(gives_an_error(with<std::int32_t>(file, variable + field::VDR::MaxRec, -2)));
    REQUIRE(gives_an_error(with<std::int32_t>(file, variable + field::VDR::zDimSizes, -4)));
}

TEST_CASE("A compressed file that can't be decompressed gives an error", "[damaged]")
{
    using enum cdf::cdf_compression_type;
    for (const auto compression : { gzip_compression, rle_compression })
    {
        const auto file = small_file(no_compression, compression);
        const auto size = get<std::uint64_t>(file, CCR_offset + field::CCR::uSize);
        for (const std::uint64_t damaged_size : { std::uint64_t { 0 }, size - 1, size + 1,
                 std::uint64_t { 1 } << 45, ~std::uint64_t { 0 } - 8, ~std::uint64_t { 0 } })
        {
            CAPTURE(static_cast<int>(compression), damaged_size);
            REQUIRE(gives_an_error(with(file, CCR_offset + field::CCR::uSize, damaged_size)));
        }
        REQUIRE(gives_an_error(
            with<std::uint64_t>(file, CCR_offset + field::CCR::CPRoffset, std::size(file))));
    }
    const auto file = small_file(no_compression, gzip_compression);
    REQUIRE(
        gives_an_error(with<std::uint32_t>(file, CCR_offset + field::CCR::data + 12, 0xdeadbeef)));
}

TEST_CASE("Version 2.4 files shortened by a newer library load like newer ones", "[damaged]")
{
    // NASA's library removes the unused bytes of old records when it updates a file.
    constexpr std::size_t release_offset = CDR_offset + 16;
    const auto file = resource("ac_h2_sis_20101105_v06.cdf");
    REQUIRE(get<std::int32_t>(file, release_offset) == 5);
    const auto expected = cdf::io::load(file);
    const auto updated = cdf::io::load(with<std::int32_t>(file, release_offset, 4));
    REQUIRE(updated.has_value());
    REQUIRE(updated->variables == expected->variables);
    REQUIRE(updated->attributes == expected->attributes);
}

// The rest checks nothing but the absence of crashes and endless loops, on every kind of file.
namespace
{
const auto small_files = { "rvariable.cdf", "fragmented.cdf", "sparse_records.cdf", "checksum.cdf",
    "dist_4d.cdf", "a_compressed_cdf.cdf", "col_major_strings.cdf",
    "uy_proton-distributions_swoops_00000000_v01.cdf" };
const auto bigger_files = { "a_cdf_with_compressed_vars.cdf", "many_compressed_blocks.cdf",
    "ac_k0_mfi_00000000_v01.cdf", "ia_k0_epi_19970102_v01.cdf", "ge_k0_cpi_19921231_v02.cdf",
    "a_rle_compressed_cdf.cdf" };

void survives(const bytes_t& file)
{
    (void)gives_an_error(file);
}
}

TEST_CASE("Cut files don't crash", "[damaged]")
{
    for (const auto* name : small_files)
    {
        const auto file = resource(name);
        const auto step = std::max<std::size_t>(1, std::size(file) / 1000);
        for (std::size_t size = 0; size < std::size(file); size += step)
            survives({ std::cbegin(file), std::cbegin(file) + size });
    }
    SUCCEED();
}

TEST_CASE("No value of a record field crashes", "[damaged]")
{
    // The longest names and copyrights are 256 bytes, all fields but the dimensions come before.
    constexpr std::size_t fields_size = 360;
    for (const auto* name : small_files)
    {
        const auto file = resource(name);
        for (const auto& record : records_of(file))
        {
            const auto end = std::min(record.offset + std::min(record.size, fields_size),
                std::size(file) - sizeof(std::uint32_t));
            for (auto at = record.offset; at < end; at += sizeof(std::uint32_t))
                for (const std::uint32_t value : { 0U, 1U, 2U, 0x7fffffffU, 0x80000000U,
                         0xffffffffU, static_cast<std::uint32_t>(record.offset) })
                    survives(with(file, at, value));
        }
    }
}

TEST_CASE("Random damages don't crash", "[damaged]")
{
    std::mt19937 random { 42 };
    const auto any_below = [&](std::size_t limit) { return random() % limit; };
    for (const auto& [names, tries] : { std::pair { small_files, 2000 }, { bigger_files, 300 } })
        for (const auto* name : names)
        {
            const auto file = resource(name);
            for (int i = 0; i < tries; ++i)
            {
                auto damaged = file;
                for (auto count = 1 + any_below(8); count > 0; --count)
                    damaged[any_below(std::size(damaged))] = static_cast<char>(any_below(256));
                survives(damaged);
            }
        }
    SUCCEED();
}
