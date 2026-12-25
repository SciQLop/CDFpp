#include <catch2/catch_all.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cdfpp_config.h>
#ifndef CDFpp_USE_LIBDEFLATE
#include "cdfpp/cdf-io/zlib.hpp"
#endif
#include <cstdint>
#include <numeric>


#ifndef CDFpp_USE_LIBDEFLATE
no_init_vector<char> build_ref()
{
    no_init_vector<char> ref(16000);
    std::iota(std::begin(ref), std::end(ref), 1);
    return ref;
}
TEST_CASE("IDEMPOTENCY check", "")
{
    const no_init_vector<char> ref = build_ref();
    no_init_vector<char> w(std::size(ref));
    auto w2 = cdf::io::zlib::gzdeflate(ref);
    cdf::io::zlib::gzinflate(w2, w.data(), std::size(ref));
    w2 = cdf::io::zlib::gzdeflate(w);
    cdf::io::zlib::gzinflate(w2, w.data(), std::size(ref));
    REQUIRE(ref == w);
}

TEST_CASE("Data too big for zlib's 32-bit sizes goes through in parts", "")
{
    using namespace cdf::io::zlib::_internal;
    const auto ref = build_ref();
    for (const std::size_t part : { 1, 7, 1000, 16000, 100000 })
    {
        CAPTURE(part);
        const auto compressed = impl_deflate(ref, 6, part);
        REQUIRE(compressed == cdf::io::zlib::gzdeflate(ref, 6));
        no_init_vector<char> w(std::size(ref));
        REQUIRE(impl_inflate(compressed, w.data(), std::size(w), part) == std::size(w));
        REQUIRE(w == ref);
        no_init_vector<char> too_big(std::size(ref) + 1);
        REQUIRE(impl_inflate(compressed, too_big.data(), std::size(too_big), part) == std::size(ref));
        REQUIRE(impl_inflate(compressed, w.data(), std::size(w) - 1, part) == 0);
        const no_init_vector<char> cut(std::cbegin(compressed), std::cend(compressed) - 1);
        REQUIRE(impl_inflate(cut, w.data(), std::size(w), part) == 0);
    }
}
#else
TEST_CASE("Skip check", "")
{}
#endif
