#include "pmnfo/md5.h"
#include "test_support.h"

#include <string>
#include <vector>

namespace {

std::string hex_of(const std::string& text) {
    return pmnfo::md5_hex(
        pmnfo::md5(reinterpret_cast<const std::uint8_t*>(text.data()), text.size()));
}

} // namespace

void run_md5_tests() {
    // RFC 1321, appendix A.5 test suite.
    TEST_ASSERT_EQ(hex_of(""), "d41d8cd98f00b204e9800998ecf8427e");
    TEST_ASSERT_EQ(hex_of("a"), "0cc175b9c0f1b6a831c399e269772661");
    TEST_ASSERT_EQ(hex_of("abc"), "900150983cd24fb0d6963f7d28e17f72");
    TEST_ASSERT_EQ(hex_of("message digest"), "f96b697d7cb7938d525a2f31aaf161d0");
    TEST_ASSERT_EQ(hex_of("abcdefghijklmnopqrstuvwxyz"), "c3fcd3d76192e4007dfb496cca67e13b");
    TEST_ASSERT_EQ(hex_of("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789"),
                   "d174ab98d277d9f5a5611c2c9f419d9f");
    TEST_ASSERT_EQ(hex_of("1234567890123456789012345678901234567890123456789012345678901234567890"
                          "1234567890"),
                   "57edf4a22be3c955ac49da2e2107b67a");
    // Padding boundaries: 55, 56 and 64 bytes.
    TEST_ASSERT_EQ(hex_of(std::string(55, 'x')), "04364420e25c512fd958a70738aa8f72");
    TEST_ASSERT_EQ(hex_of(std::string(56, 'x')), "668a72d5ba17f08e62dabcafad6db14b");
    TEST_ASSERT_EQ(hex_of(std::string(64, 'x')), "c1bb4f81d892b2d57947682aeb252456");
}
