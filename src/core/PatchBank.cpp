// =============================================================================
// PatchBank.cpp — the 64 performances, selected and edited over MIDI
// =============================================================================
// See PatchBank.h.
//
// (c) 2026 Kris Bishop — MIT licensed.
// =============================================================================
#include "core/PatchBank.h"

#include <string.h>

#include "core/AudioConfig.h"   // JT_COLD

namespace JT {

using namespace Params::ID;

JT_COLD PatchBank::PatchBank(ParameterStore& live, SlotMedia& media,
                             uint8_t* pending, size_t pendingRecords,
                             const JpMap::Program* factory, size_t factoryCount,
                             const char* version)
    : _live(live),
      _factory(factory),
      _factoryCount(factory ? (factoryCount < kInitSlot ? factoryCount : kInitSlot) : 0),
      _slots(media, pending, pendingRecords),
      _scratch(),
      _xfer(_slots, *this, version)
{
}

// -----------------------------------------------------------------------------
// perf.* <-> Setup.  perf.midi_channel_a/b are Selects "Ch 1".."Ch 16" (index
// 0..15); the Setup speaks 1..16 as the wire does.
// -----------------------------------------------------------------------------
namespace {
uint8_t roundU8(float v) { return static_cast<uint8_t>(v < 0.0f ? 0.0f : v + 0.5f); }
} // namespace

JT_COLD Performance::Setup PatchBank::setupOf(const ParameterStore& s)
{
    Performance::Setup su;
    su.perfMode     = roundU8(s.getEngineering(PERF_MODE));
    su.splitNote    = roundU8(s.getEngineering(PERF_SPLIT_NOTE));
    su.midiChannelA = static_cast<uint8_t>(roundU8(s.getEngineering(PERF_MIDI_CHANNEL_A)) + 1u);
    su.midiChannelB = static_cast<uint8_t>(roundU8(s.getEngineering(PERF_MIDI_CHANNEL_B)) + 1u);
    su.balance      = roundU8(s.getEngineering(PERF_BALANCE));
    su.voiceSplit   = roundU8(s.getEngineering(PERF_VOICE_SPLIT));
    return su;
}

JT_COLD void PatchBank::applySetupTo(ParameterStore& s, const Performance::Setup& su,
                                     Origin origin)
{
    auto ch = [](uint8_t c) { return static_cast<float>((c >= 1 && c <= 16) ? c - 1 : 0); };
    s.beginBulk();
    s.setEngineering(PERF_MODE,           static_cast<float>(su.perfMode), origin);
    s.setEngineering(PERF_SPLIT_NOTE,     static_cast<float>(su.splitNote), origin);
    s.setEngineering(PERF_MIDI_CHANNEL_A, ch(su.midiChannelA), origin);
    s.setEngineering(PERF_MIDI_CHANNEL_B, ch(su.midiChannelB), origin);
    s.setEngineering(PERF_BALANCE,        static_cast<float>(su.balance), origin);
    s.setEngineering(PERF_VOICE_SPLIT,    static_cast<float>(su.voiceSplit), origin);
    s.endBulk();
}

// -----------------------------------------------------------------------------
// Names
// -----------------------------------------------------------------------------
JT_COLD void PatchBank::setName(const char* name)
{
    size_t i = 0;
    for (; name != nullptr && name[i] != '\0' && i < Performance::kNameLen; ++i)
        _name[i] = name[i];
    _name[i] = '\0';
}

JT_COLD void PatchBank::setLiveName(const char* name) { setName(name); }

// -----------------------------------------------------------------------------
// Factory (R7a)
// -----------------------------------------------------------------------------
JT_COLD bool PatchBank::factory(uint8_t slot, JpMap::Program& out)
{
    if (slot >= _factoryCount) return false;     // (kInitSlot is never < _factoryCount)
    memcpy(&out, &_factory[slot], sizeof out);
    return true;
}

// -----------------------------------------------------------------------------
// Select
// -----------------------------------------------------------------------------
JT_COLD bool PatchBank::select(uint8_t slot)
{
    if (slot >= SlotStore::kSlots) return false;

    // One outer bulk (they nest): the audio plane hears the old program until
    // the whole new one, sound AND setup, is in.
    const size_t n = _slots.image(slot, _img, sizeof _img);
    _live.beginBulk();
    if (n != 0) {                                            // a stored performance
        const Performance::LoadResult lr =
            Performance::load(_img, n, _live, Origin::PatchLoad);
        if (lr.status != Performance::Status::Ok) { _live.endBulk(); return false; }
        applySetupTo(_live, lr.info.setup, Origin::PatchLoad);
        setName(_slots.entry(slot).name);
    } else if (slot < _factoryCount) {                       // the factory program
        JpMap::Program p;
        memcpy(&p, &_factory[slot], sizeof p);
        const Performance::Setup su =
            JpMap::applyProgram(_live, p, channelA(), Origin::PatchLoad);
        applySetupTo(_live, su, Origin::PatchLoad);
        char nm[JpMap::kNameLen + 1];
        JpMap::programName(p, nm);
        setName(nm);
    } else {                                                 // INIT
        Performance::Setup su = setupOf(_live);              // channels kept
        su.perfMode = 0; su.splitNote = 60; su.balance = 64; su.voiceSplit = 3;
        _live.beginBulk();
        JpMap::resetLayer(_live, 0, Origin::PatchLoad);
        JpMap::resetLayer(_live, 1, Origin::PatchLoad);
        JpMap::resetShared(_live, Origin::PatchLoad);
        _live.endBulk();
        applySetupTo(_live, su, Origin::PatchLoad);
        setName("INIT");
    }
    _live.endBulk();
    _current = slot;
    return true;
}

JT_COLD bool PatchBank::onProgramChange(uint8_t channel, uint8_t program)
{
    if (program >= SlotStore::kSlots) return false;
    const Performance::Setup su = setupOf(_live);
    if (channel != su.midiChannelA && channel != su.midiChannelB) return false;
    return select(program);
}

// -----------------------------------------------------------------------------
// SysEx
// -----------------------------------------------------------------------------
JT_COLD uint32_t PatchBank::onSysEx(const uint8_t* msg, size_t n, uint32_t nowMs)
{
    if (msg == nullptr || n == 0) return JtXfer::kNone;
    if (msg[0] == 0xF0) { ++msg; --n; }                       // the body only
    if (n > 0 && msg[n - 1] == 0xF7) --n;
    if (n == 0) return JtXfer::kNone;

    // A STORE (DT1 41 dev 00 06 12 03 pp 7F ..) makes slot pp the current program.
    const bool isStore = n >= 9 && msg[0] == 0x41 && msg[4] == 0x12 &&
                         msg[5] == 0x03 && msg[6] < SlotStore::kSlots && msg[7] == 0x7F;

    const uint32_t r = _xfer.rx(msg, n, nowMs);
    if (r & JtXfer::kStored) {
        _lastChangeMs = nowMs;
        if (isStore) _current = _xfer.lastSlot();
    }
    return r;
}

// -----------------------------------------------------------------------------
// Housekeeping
// -----------------------------------------------------------------------------
JT_COLD bool PatchBank::tick(uint32_t nowMs, bool silent)
{
    if (_xfer.tick(nowMs) & JtXfer::kStored) _lastChangeMs = nowMs;
    if (! silent || ! _slots.dirty()) return false;
    if (static_cast<uint32_t>(nowMs - _lastChangeMs) < kFlushQuietMs) return false;
    return _slots.flushOne();
}

} // namespace JT
