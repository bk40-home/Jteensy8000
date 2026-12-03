// =============================================================================
// test_patch_store.cpp — JpMap, SlotStore, JtXfer (patch-store Phase 1)
// =============================================================================
// Patch-store proposal rev 2 (Kris 27 Nov 2026).  The JP -> JT mapping is a
// port of the plugin importer: these cases pin the parts most easily broken
// in a port (enum maps, the layer order, the FX owner, the rounding).  The
// transfer cases pin M-vance compatibility byte for byte.
// =============================================================================
#include "doctest.h"
#include "core/JpMap.h"
#include "core/JtXfer.h"
#include "core/SlotStore.h"
#include "core/dsp/Curves.h"

#include <string.h>
#include <map>
#include <string>
#include <vector>

using namespace JT;
using namespace JT::Params;

namespace {

void drainAll(ParameterStore& s)
{
    while (s.takeNextDirty() != ParameterStore::kInvalidIndex) {}
}

// A RAM media: what flush() wrote, by slot.
struct RamMedia : SlotMedia {
    std::map<uint8_t, std::vector<uint8_t>> recs;
    int writes = 0;
    bool failWrites = false;
    size_t read(uint8_t slot, uint8_t* buf, size_t cap) override
    {
        auto it = recs.find(slot);
        if (it == recs.end() || it->second.size() > cap) return 0;
        memcpy(buf, it->second.data(), it->second.size());
        return it->second.size();
    }
    bool write(uint8_t slot, const uint8_t* d, size_t n) override
    {
        if (failWrites) return false;
        recs[slot].assign(d, d + n);
        ++writes;
        return true;
    }
};

struct FakeHost : XferHost {
    ParameterStore liveStore, scratchStore;
    Performance::Setup setup;
    int setupCalls = 0;
    ParameterStore& live() override { return liveStore; }
    ParameterStore& scratch() override { return scratchStore; }
    Performance::Setup liveSetup() override { return setup; }
    void applySetup(const Performance::Setup& s) override { setup = s; ++setupCalls; }
    const char* liveName() override { return "LIVE SOUND"; }
    uint8_t channelA() override { return 1; }
};

// A whole system: media, slots (pending space for every slot), transfer.
struct Rig {
    RamMedia media;
    std::vector<uint8_t> pool;
    SlotStore slots;
    FakeHost host;
    JtXfer xfer;
    explicit Rig(size_t poolRecords = SlotStore::kSlots)
        : pool(poolRecords * SlotStore::kMaxRecord),
          slots(media, pool.data(), poolRecords),
          xfer(slots, host, "1.2.3")
    {
        slots.begin();
    }
    // Feed one whole message (F0 .. F7).
    uint32_t feed(const std::vector<uint8_t>& m, uint32_t now = 0)
    {
        return xfer.rx(m.data() + 1, m.size() - 2, now);
    }
    std::vector<std::vector<uint8_t>> drain()
    {
        std::vector<std::vector<uint8_t>> out;
        uint8_t buf[JtXfer::kMsgMax];
        size_t n;
        while ((n = xfer.next(buf, sizeof buf)) != 0) out.emplace_back(buf, buf + n);
        return out;
    }
};

std::vector<uint8_t> dt1(uint8_t a3, uint8_t a2, uint8_t a1, uint8_t a0,
                         const uint8_t* d, size_t len)
{
    std::vector<uint8_t> m(len + 12);
    m.resize(JtXfer::dt1(m.data(), a3, a2, a1, a0, d, len));
    return m;
}

std::vector<uint8_t> rq1(uint8_t a3, uint8_t a2, uint8_t a1, uint8_t a0,
                         uint8_t s2, uint8_t s0)
{
    std::vector<uint8_t> m(16);
    m.resize(JtXfer::rq1(m.data(), a3, a2, a1, a0, 0, s2, 0, s0));
    return m;
}

void setName(uint8_t* patch, const char* name)
{
    const size_t n = strlen(name);
    for (size_t i = 0; i < JpMap::kNameLen; ++i)
        patch[i] = i < n ? static_cast<uint8_t>(name[i]) : ' ';
}

// The four DT1s of one program, as M-vance's dump / make_bank.py write them.
std::vector<std::vector<uint8_t>> programMsgs(const JpMap::Program& p, uint8_t a3, uint8_t pp)
{
    uint8_t com[JpMap::kCommonBytes];
    memcpy(com, p.upper, JpMap::kNameLen);
    com[16] = p.perf[JpMap::kPfMode]; com[17] = p.perf[JpMap::kPfSplit];
    com[18] = 0; com[19] = p.perf[JpMap::kPfBalance];
    return { dt1(a3, pp, 0x00, 0, com, sizeof com),
             dt1(a3, pp, 0x40, 0, p.upper, JpMap::kPatchBytes),
             dt1(a3, pp, 0x42, 0, p.lower, JpMap::kPatchBytes),
             dt1(a3, pp, 0x70, 0, p.perf, JpMap::kPerfBytes) };
}

// A test program: distinct UPPER / LOWER cutoffs and MFX levels.
JpMap::Program testProgram(uint8_t mode, const char* name = "TEST PROG")
{
    JpMap::Program p;
    JpMap::initProgram(p);
    setName(p.upper, name);
    setName(p.lower, "LOWER PART");
    p.upper[0x29] = 100;  p.lower[0x29] = 20;     // cutoff
    p.upper[0x3E] = 90;   p.lower[0x3E] = 10;     // MFX level (shared FX)
    p.perf[JpMap::kPfMode]    = mode;
    p.perf[JpMap::kPfSplit]   = 55;
    p.perf[JpMap::kPfBalance] = 40;
    return p;
}

} // namespace

// =============================================================================
// JpMap
// =============================================================================

TEST_CASE("JpMap: the INIT patch lands on the importer's values")
{
    ParameterStore s;
    drainAll(s);
    JpMap::applyPatch(s, JpMap::kInitPatch, 0, Origin::SysEx);
    CHECK(s.getEngineering(ID::OSC1_WAVE, 0) == doctest::Approx(13.0f));     // SuperSaw -> SSAW
    CHECK(s.getEngineering(ID::FILTER_VA_TYPE, 0) == doctest::Approx(17.0f)); // LPF -24
    CHECK(s.get(ID::FILTER_CUTOFF, 0) == doctest::Approx(1.0f));              // byte 127
    CHECK(s.getEngineering(ID::FILTER_ENGINE, 0) == doctest::Approx(1.0f));   // VA Bank
    CHECK(s.getEngineering(ID::VOICE_ENV_LAW, 0) == doctest::Approx(1.0f));   // JpEnv
    CHECK(s.getEngineering(ID::LFO2_WAVEFORM, 0) == doctest::Approx(1.0f));   // M14 TRI
}

TEST_CASE("JpMap: a Continuous byte is byte/127 normalised (setParamByCC)")
{
    uint8_t jp[JpMap::kPatchBytes];
    memcpy(jp, JpMap::kInitPatch, sizeof jp);
    jp[0x29] = 64;
    ParameterStore s;
    drainAll(s);
    JpMap::applyPatch(s, jp, 1, Origin::SysEx);
    CHECK(s.get(ID::FILTER_CUTOFF, 1) == doctest::Approx(64.0f / 127.0f));
}

TEST_CASE("JpMap: enum maps, delay time, LFO1 SYNC, lattice rounding")
{
    uint8_t jp[JpMap::kPatchBytes];
    memcpy(jp, JpMap::kInitPatch, sizeof jp);
    jp[0x1E] = 5;            // OSC1 Saw -> JvSAW 18
    jp[0x21] = 2;            // OSC2 Tri -> JvTRI 19
    jp[0x27] = 0; jp[0x28] = 0;   // HPF -12 -> 20
    jp[0x3D] = 3;            // MFX Super Chorus CLR -> 15
    jp[0x3F] = 4; jp[0x40] = 127; // Mono Long, full -> 1250 ms
    jp[0x49] = 2; jp[0x23] = 31;  // shift 0, range +6 st -> 0.5 octave: ties to even (0)
    ParameterStore s;
    drainAll(s);
    JpMap::applyPatch(s, jp, 0, Origin::SysEx);
    CHECK(s.getEngineering(ID::OSC1_WAVE, 0) == doctest::Approx(18.0f));
    CHECK(s.getEngineering(ID::OSC2_WAVE, 0) == doctest::Approx(19.0f));
    CHECK(s.getEngineering(ID::FILTER_VA_TYPE, 0) == doctest::Approx(20.0f));
    CHECK(s.getEngineering(ID::FX_MOD_EFFECT, 0) == doctest::Approx(15.0f));
    CHECK(s.getEngineering(ID::FX_DELAY_TIME, 0) == doctest::Approx(1250.0f).epsilon(0.001));
    CHECK(s.getEngineering(ID::OSC2_PITCH_OFFSET, 0) == doctest::Approx(2.0f));   // centre
    CHECK(JpMap::lfo1SyncIndex(8) == 12);     // 1/2T -> 1/4D (snapped)
    CHECK(JpMap::lfo1SyncIndex(7) == 5);      // 1/4
    CHECK(JpMap::lfo1SyncIndex(99) == 0);     // out of range: Free
}

TEST_CASE("JpMap: SINGLE puts UPPER on A; DUAL puts LOWER on A, UPPER on B; FX are UPPER's")
{
    for (uint8_t mode : { uint8_t(JpMap::kSingle), uint8_t(JpMap::kDual) }) {
        ParameterStore s;
        drainAll(s);
        const auto su = JpMap::applyProgram(s, testProgram(mode), 3, Origin::SysEx);
        const uint8_t up = mode == JpMap::kSingle ? 0 : 1, lo = 1 - up;
        CHECK(s.get(ID::FILTER_CUTOFF, up) == doctest::Approx(100.0f / 127.0f));
        CHECK(s.get(ID::FILTER_CUTOFF, lo) == doctest::Approx(20.0f / 127.0f));
        CHECK(s.get(ID::FX_MOD_MIX, 0) == doctest::Approx(90.0f / 127.0f));   // UPPER's
        CHECK(su.perfMode == mode);
        CHECK(su.splitNote == 55);
        CHECK(su.balance == 40);
        CHECK(su.voiceSplit == 3);                 // 4+4
        CHECK(su.midiChannelA == 3);               // the user's channel kept
        CHECK(su.midiChannelB == 3);               // importer 4a: B follows A
    }
}

// =============================================================================
// SlotStore
// =============================================================================

TEST_CASE("SlotStore: put is readable at once, reaches the media at flush, survives begin()")
{
    Rig r;
    ParameterStore s;
    drainAll(s);
    s.setEngineering(ID::FILTER_CUTOFF, 1234.0f, Origin::Ui, 0);
    std::vector<uint8_t> img(Performance::kMaxEncodedSize);
    const size_t len = Performance::save(s, "Kept Sound", 0, Performance::Setup{}, img.data(), img.size());
    REQUIRE(len > 0);

    JpMap::Program sh = testProgram(JpMap::kDual, "SHADOW");
    REQUIRE(r.slots.put(7, img.data(), len, &sh));
    CHECK(r.slots.entry(7).used);
    CHECK(r.slots.entry(7).hasShadow);
    CHECK(std::string(r.slots.entry(7).name) == "Kept Sound");
    CHECK(r.media.writes == 0);                    // nothing written while it may sound
    CHECK(r.slots.dirty());

    CHECK(r.slots.flush() == 1);
    CHECK_FALSE(r.slots.dirty());

    // A fresh store over the same media sees it.
    std::vector<uint8_t> pool2(SlotStore::kMaxRecord);
    SlotStore again(r.media, pool2.data(), 1);
    again.begin();
    CHECK(again.entry(7).used);
    CHECK_FALSE(again.entry(8).used);
    std::vector<uint8_t> back(Performance::kMaxEncodedSize);
    REQUIRE(again.image(7, back.data(), back.size()) == len);
    CHECK(memcmp(back.data(), img.data(), len) == 0);
    JpMap::Program shBack;
    REQUIRE(again.shadow(7, shBack));
    CHECK(memcmp(&shBack, &sh, sizeof sh) == 0);
}

TEST_CASE("SlotStore: a damaged record reads as empty; a full pool refuses; a JT put drops the shadow")
{
    Rig r(1);                                      // room for one pending record
    ParameterStore s;
    drainAll(s);
    std::vector<uint8_t> img(Performance::kMaxEncodedSize);
    const size_t len = Performance::save(s, "A", 0, Performance::Setup{}, img.data(), img.size());
    JpMap::Program sh = testProgram(JpMap::kSingle);

    REQUIRE(r.slots.put(1, img.data(), len, &sh));
    CHECK_FALSE(r.slots.put(2, img.data(), len, nullptr));   // pool full
    CHECK(r.slots.put(1, img.data(), len, nullptr));         // same slot: replaces
    CHECK_FALSE(r.slots.entry(1).hasShadow);
    r.slots.flush();

    r.media.recs[1][20] ^= 0x55;                   // damage it
    std::vector<uint8_t> pool2(SlotStore::kMaxRecord);
    SlotStore again(r.media, pool2.data(), 1);
    again.begin();
    CHECK_FALSE(again.entry(1).used);

    std::vector<uint8_t> bad = img;
    bad[len - 1] ^= 1;                             // a JTF1 with a wrong CRC
    CHECK_FALSE(r.slots.put(3, bad.data(), len, nullptr));
}

// =============================================================================
// JtXfer
// =============================================================================

TEST_CASE("JtXfer: 7-bit packing round-trips every byte value")
{
    std::vector<uint8_t> raw(256);
    for (size_t i = 0; i < raw.size(); ++i) raw[i] = static_cast<uint8_t>(i);
    for (size_t n : { size_t(1), size_t(7), size_t(8), size_t(64), size_t(256) }) {
        std::vector<uint8_t> packed(JtXfer::packedSize(n)), back(n);
        REQUIRE(JtXfer::pack7(raw.data(), n, packed.data()) == packed.size());
        for (uint8_t b : packed) CHECK(b < 0x80);
        REQUIRE(JtXfer::unpack7(packed.data(), packed.size(), back.data(), n) == n);
        CHECK(memcmp(back.data(), raw.data(), n) == 0);
    }
}

TEST_CASE("JtXfer: who is there")
{
    Rig r;
    const std::vector<uint8_t> inq = { 0xF0, 0x7E, 0x7F, 0x06, 0x01, 0xF7 };
    CHECK(r.feed(inq) == JtXfer::kIdent);
    const auto out = r.drain();
    REQUIRE(out.size() == 1);
    const std::vector<uint8_t> want = { 0xF0, 0x7E, 0x10, 0x06, 0x02, 0x7D, 'J', 'T', '8', '0', 1, 2, 3, 0, 0xF7 };
    CHECK(out[0] == want);
}

TEST_CASE("JtXfer: an M-vance program written to a slot reads back byte for byte")
{
    Rig r;
    const JpMap::Program p = testProgram(JpMap::kSplit, "SPLIT BASS");
    uint32_t bits = 0;
    for (const auto& m : programMsgs(p, 0x03, 5)) bits |= r.feed(m);
    CHECK((bits & JtXfer::kStored) != 0);
    CHECK(r.xfer.lastSlot() == 5);
    CHECK(r.slots.entry(5).used);
    CHECK(r.slots.entry(5).hasShadow);
    CHECK(std::string(r.slots.entry(5).name) == "SPLIT BASS");
    CHECK(r.slots.entry(5).perfMode == 2);

    CHECK(r.feed(rq1(0x03, 5, 0, 0, 1, 0)) == JtXfer::kReq);
    const auto out = r.drain();
    CHECK(out == programMsgs(p, 0x03, 5));         // the read-back the library page compares

    // Names only: one 32-byte common a slot.
    r.feed(rq1(0x03, 4, 0, 0, 3, 0x14));
    const auto names = r.drain();
    REQUIRE(names.size() == 3);
    for (const auto& m : names) CHECK(m.size() == 32);
    CHECK(names[1] == programMsgs(p, 0x03, 5)[0]);
}

TEST_CASE("JtXfer: a JP write with no 70 area is taken when the sender goes quiet")
{
    Rig r;
    const JpMap::Program p = testProgram(JpMap::kSingle, "NO SEVENTY");
    const auto msgs = programMsgs(p, 0x03, 9);
    for (size_t i = 0; i < 3; ++i) r.feed(msgs[i], 1000);
    CHECK_FALSE(r.slots.entry(9).used);
    CHECK(r.xfer.tick(1100) == 0);
    CHECK((r.xfer.tick(1000 + JtXfer::kJpQuietMs) & JtXfer::kStored) != 0);
    CHECK(std::string(r.slots.entry(9).name) == "NO SEVENTY");
}

TEST_CASE("JtXfer: area 71 carries a slot's JTF1 image whole; STORE keeps what plays")
{
    Rig r;
    for (const auto& m : programMsgs(testProgram(JpMap::kDual, "SOURCE"), 0x03, 2)) r.feed(m);

    // Read slot 2's image as chunks, write them to slot 40.
    r.feed(rq1(0x03, 2, 0x71, 0, 0, 0));
    const auto chunks = r.drain();
    REQUIRE(chunks.size() > 1);
    uint32_t bits = 0;
    for (auto m : chunks) {
        m[7] = 40;                                    // the slot byte (a2)
        m[m.size() - 2] = 0;                          // re-sum
        uint32_t s = 0;
        for (size_t i = 6; i < m.size() - 2; ++i) s += m[i];
        m[m.size() - 2] = static_cast<uint8_t>((128u - (s & 0x7Fu)) & 0x7Fu);
        bits |= r.feed(m);
    }
    CHECK((bits & JtXfer::kStored) != 0);
    CHECK(r.slots.entry(40).used);
    CHECK_FALSE(r.slots.entry(40).hasShadow);       // a JT write: no JP shadow
    std::vector<uint8_t> a(Performance::kMaxEncodedSize), b(Performance::kMaxEncodedSize);
    const size_t la = r.slots.image(2, a.data(), a.size());
    REQUIRE(la > 0);
    REQUIRE(r.slots.image(40, b.data(), b.size()) == la);
    CHECK(memcmp(a.data(), b.data(), la) == 0);

    // STORE what plays into slot 63.
    r.host.liveStore.setEngineering(ID::FILTER_CUTOFF, 777.0f, Origin::Ui, 0);
    r.host.setup.perfMode = 1;
    const uint8_t one = 1;
    CHECK((r.feed(dt1(0x03, 63, 0x7F, 0, &one, 1)) & JtXfer::kStored) != 0);
    CHECK(std::string(r.slots.entry(63).name) == "LIVE SOUND");
    CHECK(r.slots.entry(63).perfMode == 1);
    const size_t l63 = r.slots.image(63, b.data(), b.size());
    ParameterStore check;
    drainAll(check);
    REQUIRE(Performance::load(b.data(), l63, check).status == Performance::Status::Ok);
    CHECK(check.getEngineering(ID::FILTER_CUTOFF, 0) == doctest::Approx(777.0f).epsilon(0.001));
}

TEST_CASE("JtXfer: audition plays without saving; a bad sum is refused")
{
    Rig r;
    const auto msgs = programMsgs(testProgram(JpMap::kSingle), 0x01, 0x00);
    uint32_t bits = 0;
    for (const auto& m : msgs) bits |= r.feed(m);
    CHECK((bits & JtXfer::kTemp) != 0);
    CHECK(r.host.setupCalls == 1);
    CHECK(r.host.liveStore.get(ID::FILTER_CUTOFF, 0) == doctest::Approx(100.0f / 127.0f));
    for (uint8_t s = 0; s < SlotStore::kSlots; ++s) CHECK_FALSE(r.slots.entry(s).used);

    auto bad = msgs[1];
    bad[20] = static_cast<uint8_t>(bad[20] ^ 1);
    CHECK(r.feed(bad) == JtXfer::kBad);
}

// =============================================================================
// JpMap export (Phase 1b)
// =============================================================================

TEST_CASE("JpMap export: a program inside the invertible laws comes back byte for byte")
{
    JpMap::Program p;
    JpMap::initProgram(p);
    setName(p.upper, "ROUND TRIP");
    setName(p.lower, "ROUND TRIP");
    auto fill = [](uint8_t* b, uint8_t cutoff) {
        b[0x10] = 2;                   // LFO1 pulse
        b[0x11] = 70; b[0x12] = 20; b[0x13] = 33;
        b[0x16] = 44;                  // X-MOD
        b[0x17] = 80;                  // OSC BALANCE
        b[0x18] = 1;                   // LFO1 & ENV -> OSC2
        b[0x19] = 100; b[0x1A] = 64;   // depths >= 64: the sign is positive
        b[0x1B] = 90; b[0x1C] = 10; b[0x1D] = 50;
        b[0x1E] = 0; b[0x1F] = 50; b[0x20] = 90;           // SuperSaw detune / mix
        b[0x21] = 0; b[0x25] = 64; b[0x26] = 40;           // OSC2 Square, PW, PWM
        b[0x22] = 1;                   // sync
        b[0x23] = 37; b[0x49] = 3;     // RANGE +12, SHIFT +1 oct
        b[0x24] = 50;                  // FINE centre
        b[0x27] = 1; b[0x28] = 1;      // BPF -24
        b[0x29] = cutoff; b[0x2A] = 33; b[0x2B] = 70;
        b[0x2C] = 96; b[0x2D] = 64; b[0x2E] = 100;
        b[0x2F] = 1; b[0x30] = 60; b[0x31] = 90; b[0x32] = 40;
        b[0x33] = 110; b[0x34] = 64; b[0x35] = 88;
        b[0x36] = 0; b[0x37] = 70; b[0x38] = 127; b[0x39] = 30;
        b[0x3B] = 70; b[0x3C] = 58;    // TONE
        b[0x3D] = 5; b[0x3E] = 77;     // Flanger Deep
        b[0x3F] = 4; b[0x40] = 100; b[0x41] = 62; b[0x42] = 50;   // Mono Long
        b[0x43] = 2; b[0x44] = 12;
        b[0x45] = 1; b[0x46] = 30;     // glide
        b[0x47] = 1; b[0x48] = 1;      // mono, legato
    };
    fill(p.upper, 100);
    fill(p.lower, 20);                 // a LOWER with its own cutoff, the same FX
    p.perf[JpMap::kPfMode] = JpMap::kDual;
    p.perf[JpMap::kPfSplit] = 48;
    p.perf[JpMap::kPfBalance] = 90;
    p.perf[JpMap::kPfVoiceSplit] = 2;
    p.perf[JpMap::kPfLfo1SyncUpper] = 7;   // 1/4
    p.perf[JpMap::kPfLfo1SyncLower] = 4;   // 1/8

    ParameterStore s;
    drainAll(s);
    const Performance::Setup su = JpMap::applyProgram(s, p, 1, Origin::SysEx);
    JpMap::Program e;
    JpMap::exportProgram(s, su, "ROUND TRIP", e);

    for (size_t k = 0; k < 0x4A; ++k) {
        if (k == 0x14 || k == 0x3A) continue;   // no JT parameter: kInitPatch's
        INFO("patch byte " << k);
        CHECK(e.upper[k] == p.upper[k]);
        CHECK(e.lower[k] == p.lower[k]);
    }
    for (size_t k = 0; k <= JpMap::kPfLfo1SyncLower; ++k) {
        INFO("perf byte " << k);
        CHECK(e.perf[k] == p.perf[k]);
    }
}

TEST_CASE("JpMap export: the named losses")
{
    JpMap::Program p;
    JpMap::initProgram(p);
    p.upper[0x19] = 40;      // LFO1 -> pitch, negative: comes back positive
    p.upper[0x23] = 30;      // OSC2 RANGE +5 st: an octave lattice
    p.upper[0x3F] = 0; p.upper[0x40] = 1;   // delay at the 10 ms floor
    ParameterStore s;
    drainAll(s);
    const auto su = JpMap::applyProgram(s, p, 1, Origin::SysEx);
    JpMap::Program e;
    JpMap::exportProgram(s, su, "LOSSES", e);
    CHECK(e.upper[0x19] == 64 + 24);         // |40 - 64| * 2 = 48 -> 64 + 24
    CHECK(e.upper[0x23] == 25);              // +5 st rounded to 0 oct on import
    CHECK(e.upper[0x40] == 0);               // the floor exports as 0
    CHECK(JpMap::lfo1SyncToJp(8) == 1);      // 1/32 -> 1/16
    CHECK(JpMap::lfo1SyncToJp(JpMap::lfo1SyncIndex(16)) == 16);   // exact values round-trip
}

TEST_CASE("JtXfer: a slot stored from the panel answers a JP read with its export, not INIT")
{
    Rig r;
    r.host.liveStore.set(ID::FILTER_CUTOFF, 33.0f / 127.0f, Origin::Ui, 0);
    r.host.liveStore.setEngineering(ID::OSC1_WAVE, 18.0f, Origin::Ui, 0);   // JvSAW
    r.host.setup = Performance::Setup{};                                   // Single
    const uint8_t one = 1;
    REQUIRE((r.feed(dt1(0x03, 12, 0x7F, 0, &one, 1)) & JtXfer::kStored) != 0);
    CHECK_FALSE(r.slots.entry(12).hasShadow);

    r.feed(rq1(0x03, 12, 0, 0, 1, 0));
    const auto out = r.drain();
    REQUIRE(out.size() == 4);
    const uint8_t* up = out[1].data() + 10;        // F0 41 10 00 06 12 03 0C 40 00 | data
    CHECK(std::string(reinterpret_cast<const char*>(up), 10) == "LIVE SOUND");
    CHECK(up[0x29] == 33);                         // cutoff
    CHECK(up[0x1E] == 5);                          // JvSAW -> JP Saw
}
