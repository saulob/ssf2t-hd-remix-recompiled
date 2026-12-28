// The instructions ReXGlue 0.16.1 translates correctly: condition register aliases, rotld, mftbu and mtfsf with a mask.
// tests/data/ppc_instructions holds what the generators of 0.16.0 and 0.16.1 write for the same code, and this program
// runs both. tools/test-rexglue-0161.ps1 checks that the pinned generator still writes the second. No window, no game files.
// Run: ssf2t_ppc_instructions_tests [--defect=<name in kDefects>]

#include <cstdint>
#include <cstdio>
#include <functional>
#include <optional>
#include <stdexcept>
#include <string>

#include <xmmintrin.h>

#include "ssf2t_hd_remix_pch.h"

#include "native_checks.h"

using namespace ssf2t::test;

namespace {

std::optional<uint64_t> g_fixed_time;
uint64_t TimeBase() { return g_fixed_time ? *g_fixed_time : rex::Clock::QueryGuestTickCount(); }

#undef REX_QUERY_TIMEBASE
#define REX_QUERY_TIMEBASE() TimeBase()

namespace current {
#undef DEFINE_REX_FUNC
#define DEFINE_REX_FUNC(name) [[maybe_unused]] void name(PPCContext& __restrict ctx, [[maybe_unused]] uint8_t* base)
#include "data/ppc_instructions/generated-0.16.1.inc"
}  // namespace current

namespace previous {
#include "data/ppc_instructions/generated-0.16.0.inc"
}  // namespace previous

struct Code {
  PPCFunc* crnot = current::xstart;
  PPCFunc* crclr = current::sub_82001008;
  PPCFunc* crset = current::sub_82001010;
  PPCFunc* crmove = current::sub_82001018;
  PPCFunc* rotld = current::sub_82001020;
  PPCFunc* rotld_record = current::sub_82001028;
  PPCFunc* mftb = current::sub_82001030;
  PPCFunc* mftbu = current::sub_82001038;
  PPCFunc* mtfsf_first = current::sub_82001040;
  PPCFunc* mtfsf_last = current::sub_82001048;
  PPCFunc* mtfsf_all = current::sub_82001050;
};

constexpr Code kPrevious{previous::xstart,       previous::sub_82001008, previous::sub_82001010, previous::sub_82001018,
                         previous::sub_82001020, previous::sub_82001028, previous::sub_82001030, previous::sub_82001038,
                         previous::sub_82001040, previous::sub_82001048, previous::sub_82001050};

constexpr char kNot[] = "crnot stores the opposite of its bit";
constexpr char kClear[] = "crclr clears its bit";
constexpr char kSet[] = "crset sets its bit";
constexpr char kMove[] = "crmove copies its bit";
constexpr char kOtherBits[] = "a condition register instruction leaves the other bits alone";
constexpr char kRotate[] = "rotld turns a 64 bit value left by the low 6 bits of the count";
constexpr char kRecord[] = "rotld. compares its result with 0";
constexpr char kTime[] = "mftb reads the whole time base";
constexpr char kTimeUpper[] = "mftbu reads the upper half of the time base";
constexpr char kLastField[] = "mtfsf 1 sets the rounding mode and nothing else";
constexpr char kFirstField[] = "mtfsf 128 leaves the rounding mode alone";
constexpr char kAllFields[] = "mtfsf 255 sets the rounding mode";

enum class Defect { kNone, kGenerator0160, kMaskInverted, kLowHalf, kCrSwapped, kRotatesRight };

const DefectCase<Defect> kDefects[] = {
    {Defect::kGenerator0160, "generator-0160", {kNot, kClear, kSet, kMove, kRotate, kRecord, kTimeUpper, kLastField, kFirstField},
     {kTime, kAllFields, kOtherBits}},
    {Defect::kMaskInverted, "mtfsf-mask-inverted", {kLastField, kFirstField}, {kAllFields}},
    {Defect::kLowHalf, "mftbu-low-half", {kTimeUpper}, {kTime}},
    {Defect::kCrSwapped, "cr-operation-wrong", {kClear, kSet}, {kNot, kMove, kOtherBits}},
    {Defect::kRotatesRight, "rotates-right", {kRotate}, {kNot, kTimeUpper}, {kRecord}, "it compares the rotated value"},
};

void LowHalf(PPCContext& __restrict ctx, uint8_t*) { ctx.r3.u64 = uint32_t(TimeBase()); }
void RotateRight(PPCContext& __restrict ctx, uint8_t*) { ctx.r3.u64 = __builtin_rotateright64(ctx.r4.u64, ctx.r5.u8 & 0x3F); }

Code CodeWith(Defect defect) {
  Code code;
  switch (defect) {
    case Defect::kGenerator0160: return kPrevious;
    case Defect::kMaskInverted:
      code.mtfsf_first = kPrevious.mtfsf_first;
      code.mtfsf_last = kPrevious.mtfsf_last;
      break;
    case Defect::kLowHalf: code.mftbu = LowHalf; break;
    case Defect::kCrSwapped: std::swap(code.crclr, code.crset); break;
    case Defect::kRotatesRight: code.rotld = code.rotld_record = RotateRight; break;
    case Defect::kNone: break;
  }
  return code;
}

// False when the generator left the instruction out, which stops the game there.
bool Run(PPCFunc* function, PPCContext& ctx) {
  try {
    function(ctx, nullptr);
    return true;
  } catch (const std::runtime_error&) {
    return false;
  }
}

void TestConditionRegister(const Code& code) {
  struct Case {
    PPCFunc* function;
    const char* what;
    uint8_t (*expected)(uint8_t source);
  };
  const Case cases[] = {{code.crnot, kNot, [](uint8_t source) { return uint8_t(!source); }},
                        {code.crclr, kClear, [](uint8_t) { return uint8_t(0); }},
                        {code.crset, kSet, [](uint8_t) { return uint8_t(1); }},
                        {code.crmove, kMove, [](uint8_t source) { return source; }}};
  for (uint32_t bits = 0; bits < 256; ++bits) {
    for (const Case& test : cases) {
      PPCContext ctx{};
      ctx.cr0.SetRaw(bits & 15);
      ctx.cr1.SetRaw(bits >> 4);
      const uint8_t source = ctx.cr0.gt;
      const std::string where = "cr " + std::to_string(bits);
      Expect(Run(test.function, ctx) && ctx.cr1.lt == test.expected(source), test.what, where);
      Expect(ctx.cr0.GetRaw() == (bits & 15) && (ctx.cr1.GetRaw() & 7) == ((bits >> 4) & 7), kOtherBits, where);
    }
  }
}

void TestRotate(const Code& code) {
  const uint64_t values[] = {0, 1, 0x8000000000000000, 0x0123456789ABCDEF, 0xFFFFFFFF00000000, ~uint64_t(0)};
  for (const uint64_t value : values) {
    for (const uint64_t count : {0, 1, 4, 31, 32, 63, 64, 65, 0x1C0}) {
      const unsigned turn = count & 63;
      const uint64_t expected = turn ? value << turn | value >> (64 - turn) : value;
      const std::string where = std::to_string(value) + " by " + std::to_string(count);
      PPCContext ctx{};
      ctx.r4.u64 = value;
      ctx.r5.u64 = count;
      Expect(Run(code.rotld, ctx) && ctx.r3.u64 == expected, kRotate, where);
      ctx.r3.u64 = 0;
      // The console runs titles in 32 bit mode, where a record form compares the low word.
      const int32_t low = int32_t(expected);
      Expect(Run(code.rotld_record, ctx) && ctx.cr0.lt == (low < 0) && ctx.cr0.gt == (low > 0) && ctx.cr0.eq == (low == 0),
             kRecord, where);
    }
  }
}

void TestTimeBase(const Code& code) {
  for (const uint64_t time : {uint64_t(0x0000000500000007), uint64_t(0xFFFFFFFF), uint64_t(0x100000000), ~uint64_t(0)}) {
    g_fixed_time = time;
    PPCContext ctx{};
    Expect(Run(code.mftb, ctx) && ctx.r3.u64 == time, kTime, std::to_string(time));
    Expect(Run(code.mftbu, ctx) && ctx.r3.u64 == time >> 32, kTimeUpper, std::to_string(time));
  }
  g_fixed_time.reset();
  // The loop of a title that reads both halves of a clock that runs.
  PPCContext upper{}, whole{}, again{};
  bool same = false;
  for (int i = 0; i < 100 && !same; ++i) {
    Run(code.mftbu, upper);
    Run(code.mftb, whole);
    Run(code.mftbu, again);
    same = upper.r3.u64 == again.r3.u64;
  }
  Expect(whole.r3.u64 != 0, kTime, "the running clock");
  Expect(same && upper.r3.u64 == whole.r3.u64 >> 32, kTimeUpper, "the running clock");
}

uint32_t RoundingMode(PPCContext& ctx) { return ctx.fpscr.LoadFromHost() & 3; }

// The processor itself rounds as the guest asked: 1/3 up and -1/3 down differ from the nearest value by one bit.
bool RoundsAs(uint32_t mode) {
  volatile double one = 1.0, three = 3.0, minus = -1.0;
  const double up = one / three, down = minus / three;
  const uint64_t up_bits = std::bit_cast<uint64_t>(up), down_bits = std::bit_cast<uint64_t>(down);
  return up_bits == (mode == 2 ? 0x3FD5555555555556 : 0x3FD5555555555555) &&
         down_bits == (mode == 3 ? 0xBFD5555555555556 : 0xBFD5555555555555);
}

void TestFpscr(const Code& code) {
  const unsigned host = _mm_getcsr();
  for (uint32_t before = 0; before < 4; ++before) {
    for (uint32_t wanted = 0; wanted < 4; ++wanted) {
      const std::string where = "mode " + std::to_string(before) + " to " + std::to_string(wanted);
      const auto after = [&](PPCFunc* function, uint32_t value) {
        _mm_setcsr(host);
        PPCContext ctx{};
        ctx.fpscr.LoadFromHost();
        ctx.fpscr.StoreToHost(before);
        ctx.f1.u64 = value;
        const bool ran = Run(function, ctx);
        const uint32_t mode = RoundingMode(ctx);
        return ran && RoundsAs(mode) ? mode : 99u;
      };
      Expect(after(code.mtfsf_last, wanted) == wanted, kLastField, where);
      Expect(after(code.mtfsf_first, wanted | wanted << 28) == before, kFirstField, where);
      Expect(after(code.mtfsf_all, wanted) == wanted, kAllFields, where);
    }
  }
  _mm_setcsr(host);
}

void RunTests(const Code& code) {
  TestConditionRegister(code);
  TestRotate(code);
  TestTimeBase(code);
  TestFpscr(code);
}

}  // namespace

int main(int argc, char** argv) {
  NoCrashDialogs();
  const DefectCase<Defect>* chosen = nullptr;
  for (const DefectCase<Defect>& known : kDefects) {
    if (argc == 2 && argv[1] == std::string("--defect=") + known.name) chosen = &known;
  }
  if (argc > 1 && !chosen) {
    std::printf("usage: %s [--defect=<name>], where <name> is one of:\n", argv[0]);
    for (const DefectCase<Defect>& known : kDefects) std::printf("  %s\n", known.name);
    return 2;
  }
  FailIfStuck(std::chrono::seconds(120));
  RunTests(Code{});
  const int healthy_failures = g_failures;
  if (chosen && healthy_failures == 0) {
    std::printf("with the defect\n");
    g_defective = true;
    RunTests(CodeWith(chosen->defect));
  }
  std::printf("%d checks, %d failures\n", g_checks, g_failures);
  return Verdict(chosen, healthy_failures);
}
