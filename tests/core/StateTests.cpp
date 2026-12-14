#include "emu/State.h"

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace {

struct Sample {
    std::uint8_t a = 0;
    std::uint32_t b = 0;
    std::array<std::uint16_t, 3> regs{};
    std::vector<std::uint8_t> ram;
    std::string name;
    bool flag = false;

    template <class Self, class Archive>
    static void serialize(Self& self, Archive& ar)
    {
        ar.section("sample");
        ar.io(self.a);
        ar.io(self.b);
        ar.io(self.regs);
        ar.io(self.ram);
        ar.io(self.name);
        ar.io(self.flag);
    }
};

} // namespace

TEST_CASE("state round-trips every supported field type")
{
    Sample in;
    in.a = 0x12;
    in.b = 0xDEADBEEF;
    in.regs = {1, 2, 0xFFFF};
    in.ram = {9, 8, 7, 6, 5};
    in.name = "cpu";
    in.flag = true;

    emu::StateWriter w;
    Sample::serialize(std::as_const(in), w);

    Sample out;
    emu::StateReader r(w.data());
    Sample::serialize(out, r);

    CHECK(r.atEnd());
    CHECK(out.a == in.a);
    CHECK(out.b == in.b);
    CHECK(out.regs == in.regs);
    CHECK(out.ram == in.ram);
    CHECK(out.name == in.name);
    CHECK(out.flag == in.flag);
}

TEST_CASE("state reader rejects truncated data")
{
    Sample in;
    in.ram.resize(100);
    emu::StateWriter w;
    Sample::serialize(std::as_const(in), w);

    auto bytes = w.data();
    bytes.resize(bytes.size() - 1);

    Sample out;
    emu::StateReader r(bytes);
    CHECK_THROWS_AS(Sample::serialize(out, r), emu::StateError);
}

TEST_CASE("state reader rejects a mismatched section")
{
    emu::StateWriter w;
    w.section("ppu");

    emu::StateReader r(w.data());
    CHECK_THROWS_AS(r.section("cpu"), emu::StateError);
}

TEST_CASE("state reader rejects absurd vector sizes instead of allocating")
{
    emu::StateWriter w;
    w.io(std::uint64_t{1} << 60);

    std::vector<std::uint32_t> v;
    emu::StateReader r(w.data());
    CHECK_THROWS_AS(r.io(v), emu::StateError);
}
