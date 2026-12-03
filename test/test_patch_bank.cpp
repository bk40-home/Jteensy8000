// =============================================================================
// test_patch_bank.cpp — PatchBank: select, Program Change, STORE, flush policy
// =============================================================================
// Patch-store Phase 2 (Kris 30 Nov 2026).  The firmware-independent half of
// the Teensy's patch handling: what a select / store / audition does to the
// live store, and when flash may be written.
// =============================================================================
#include "doctest.h"
#include "core/PatchBank.h"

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

struct RamMedia : SlotMedia {
    std::map<uint8_t, std::vector<uint8_t>> recs;
    int writes = 0;
    size_t read(uint8_t slot, uint8_t* buf, size_t cap) override
    {
        auto it = recs.find(slot);
        if (it == recs.end() || it->second.size() > cap) return 0;
        memcpy(buf, it->second.data(), it->second.size());
        return it->second.size();
    }
    bool write(uint8_t slot, const uint8_t* d, size_t n) override
    {
        recs[slot].assign(d, d + n);
        ++writes;
        return true;
    }
};

void setName(uint8_t* patch, const char* name)
{
    const size_t n = strlen(name);
    for (size_t i = 0; i < JpMap::kNameLen; ++i)
        patch[i] = i < n ? static_cast<uint8_t>(name[i]) : ' ';
}

// Two factory programs: slot 0 cutoff 100, slot 1 cutoff 20 (DUAL).
std::vector<JpMap::Program> makeFactory()
{
    std::vector<JpMap::Program> f(2);
    for (auto& p : f) JpMap::initProgram(p);
    setName(f[0].upper, "FACTORY ONE");
    f[0].upper[0x29] = 100;
    setName(f[1].upper, "FACTORY TWO");
    f[1].upper[0x29] = 20;
    f[1].perf[JpMap::kPfMode] = JpMap::kDual;
    return f;
}

struct Bench {
    ParameterStore live;
    RamMedia media;
    std::vector<uint8_t> pool;
    std::vector<JpMap::Program> factory;
    PatchBank bank;
    Bench()
        : pool(SlotStore::kSlots * SlotStore::kMaxRecord),
          factory(makeFactory()),
          bank(live, media, pool.data(), SlotStore::kSlots,
               factory.data(), factory.size(), "0.9.0")
    {
        drainAll(live);
        bank.begin();
    }
    uint32_t store(uint8_t slot, const char* name, uint32_t now)
    {
        std::vector<uint8_t> d(name ? 1 + 16 : 1, ' ');   // no name: the 1-byte form
        d[0] = 1;
        for (size_t i = 0; name && name[i] && i < 16; ++i) d[1 + i] = static_cast<uint8_t>(name[i]);
        std::vector<uint8_t> m(12 + d.size());
        m.resize(JtXfer::dt1(m.data(), 0x03, slot, 0x7F, 0x00, d.data(), d.size()));
        return bank.onSysEx(m.data(), m.size(), now);
    }
};

} // namespace

TEST_CASE("PatchBank: an empty slot selects its factory program; slot 64 is INIT")
{
    Bench b;
    REQUIRE(b.bank.select(0));
    CHECK(b.bank.currentSlot() == 0);
    CHECK(std::string(b.bank.currentName()) == "FACTORY ONE");
    CHECK(b.live.get(ID::FILTER_CUTOFF, 0) == doctest::Approx(100.0f / 127.0f));

    REQUIRE(b.bank.select(1));                          // DUAL: UPPER -> B
    CHECK(b.live.getEngineering(ID::PERF_MODE) == doctest::Approx(1.0f));
    CHECK(b.live.get(ID::FILTER_CUTOFF, 1) == doctest::Approx(20.0f / 127.0f));

    b.live.setEngineering(ID::PERF_MIDI_CHANNEL_A, 4.0f, Origin::Ui);   // Ch 5
    REQUIRE(b.bank.select(PatchBank::kInitSlot));
    CHECK(std::string(b.bank.currentName()) == "INIT");
    CHECK(b.live.getEngineering(ID::PERF_MODE) == doctest::Approx(0.0f));
    CHECK(b.live.getEngineering(ID::PERF_MIDI_CHANNEL_A) == doctest::Approx(4.0f));   // kept
    const size_t i = ParameterStore::indexOf(ID::FILTER_CUTOFF);
    CHECK(b.live.getEngineering(ID::FILTER_CUTOFF, 0) ==
          doctest::Approx(Params::kParams[i].def));

    CHECK_FALSE(b.bank.select(64));                     // out of range: nothing
}

TEST_CASE("PatchBank: STORE keeps what plays, under its new name, as the current program")
{
    Bench b;
    b.bank.select(0);
    b.live.setEngineering(ID::FILTER_RESONANCE, 0.7f, Origin::Ui, 0);   // an edit
    b.live.setEngineering(ID::PERF_SPLIT_NOTE, 48.0f, Origin::Ui);
    CHECK((b.store(10, "MY EDIT", 1000) & JtXfer::kStored) != 0);
    CHECK(b.bank.currentSlot() == 10);
    CHECK(std::string(b.bank.currentName()) == "MY EDIT");
    CHECK(std::string(b.bank.slots().entry(10).name) == "MY EDIT");

    b.bank.select(PatchBank::kInitSlot);               // away and back
    REQUIRE(b.bank.select(10));
    CHECK(b.live.getEngineering(ID::FILTER_RESONANCE, 0) == doctest::Approx(0.7f));
    CHECK(b.live.getEngineering(ID::PERF_SPLIT_NOTE) == doctest::Approx(48.0f));
    CHECK(std::string(b.bank.currentName()) == "MY EDIT");

    CHECK((b.store(11, nullptr, 1100) & JtXfer::kStored) != 0);   // no name: the name stays
    CHECK((b.store(12, "", 1100) & JtXfer::kStored) != 0);        // all blank: the same
    CHECK(std::string(b.bank.slots().entry(11).name) == "MY EDIT");
    CHECK(std::string(b.bank.slots().entry(12).name) == "MY EDIT");
}

TEST_CASE("PatchBank: Program Change only on layer A's or B's channel")
{
    Bench b;
    b.live.setEngineering(ID::PERF_MIDI_CHANNEL_A, 0.0f, Origin::Ui);   // Ch 1
    b.live.setEngineering(ID::PERF_MIDI_CHANNEL_B, 1.0f, Origin::Ui);   // Ch 2
    CHECK(b.bank.onProgramChange(2, 0));                // layer B's channel
    CHECK(b.bank.currentSlot() == 0);
    // Factory program 0 is a .syx-style program: both parts follow layer A's
    // channel (importer 4a), so channel 2 no longer selects.
    CHECK_FALSE(b.bank.onProgramChange(2, 1));
    CHECK(b.bank.onProgramChange(1, 1));
    CHECK(b.bank.currentSlot() == 1);
    CHECK_FALSE(b.bank.onProgramChange(9, 0));          // another channel
    CHECK_FALSE(b.bank.onProgramChange(1, 64));         // past the bank
    CHECK(b.bank.currentSlot() == 1);
}

TEST_CASE("PatchBank: flash is written only while silent, quietly, one record a pass")
{
    Bench b;
    b.store(3, "A", 1000);
    b.store(4, "B", 1000);
    CHECK(b.bank.slots().pendingCount() == 2);

    CHECK_FALSE(b.bank.tick(1100, true));                // too soon after the change
    CHECK_FALSE(b.bank.tick(2000, false));               // a note sounds
    CHECK(b.media.writes == 0);
    CHECK(b.bank.tick(2000, true));                      // one record
    CHECK(b.media.writes == 1);
    CHECK(b.bank.tick(2001, true));                      // the next
    CHECK(b.media.writes == 2);
    CHECK_FALSE(b.bank.tick(2002, true));                // nothing left
    CHECK_FALSE(b.bank.slots().dirty());

    // What reached the media survives a restart.
    ParameterStore live2;
    drainAll(live2);
    std::vector<uint8_t> pool2(SlotStore::kMaxRecord);
    PatchBank again(live2, b.media, pool2.data(), 1, nullptr, 0, "0.9.0");
    again.begin();
    CHECK(std::string(again.slots().entry(4).name) == "B");
}

TEST_CASE("PatchBank: SysEx is taken with or without F0 / F7; replies are queued")
{
    Bench b;
    const uint8_t inq[] = { 0xF0, 0x7E, 0x7F, 0x06, 0x01, 0xF7 };
    CHECK(b.bank.onSysEx(inq, sizeof inq, 0) == JtXfer::kIdent);
    uint8_t out[JtXfer::kMsgMax];
    CHECK(b.bank.nextOut(out, sizeof out) == JtXfer::kIdentLen);
    CHECK(b.bank.onSysEx(inq + 1, sizeof inq - 2, 0) == JtXfer::kIdent);   // bare body

    // Reading an empty slot answers with its factory program's JP bytes.
    uint8_t rq[16];
    const size_t n = JtXfer::rq1(rq, 0x03, 0, 0, 0, 0, 1, 0, 0x14);   // slot 1, name only
    b.bank.nextOut(out, sizeof out);                                  // (the ident)
    CHECK(b.bank.onSysEx(rq, n, 0) == JtXfer::kReq);
    REQUIRE(b.bank.nextOut(out, sizeof out) == 32);
    CHECK(std::string(reinterpret_cast<const char*>(out + 10), 11) == "FACTORY ONE");
}
