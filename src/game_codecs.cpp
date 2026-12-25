#include "game_codecs.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <set>

#include "cpu.h"
#include "elf_loader.h"
#include "memory.h"

namespace game_codecs {
namespace {

#define EA_CORE "_ZN2EA5Audio4Core"

// EA::Audio::Core::Decoder, as DecoderRegistry::DecoderFactory lays it out.
constexpr u32 kDecoderStartSample = 0x20u;  // of the chunk being decoded
constexpr u32 kDecoderFeeds = 0x28u;        // offset of the queued chunks from the decoder
constexpr u32 kDecoderNextFeed = 0x33u, kDecoderCurrentFeed = 0x35u, kDecoderFeedCount = 0x36u;
// One queued chunk
constexpr u32 kFeedSize = 0x20u;
constexpr u32 kFeedData = 0x08u, kFeedStart = 0x10u, kFeedSamples = 0x14u, kFeedBytes = 0x18u, kFeedContinues = 0x1cu;
// EA::Audio::Core::SampleBuffer: one run of floats per channel
constexpr u32 kBufferSize = 0x14u;
constexpr u32 kBufferSystem = 0x00u, kBufferData = 0x04u, kBufferStride = 0x0eu, kBufferChannels = 0x10u;
// EA::Audio::Core::System: decoders only use its allocator
constexpr u32 kSystemSize = 0x160u, kSystemAllocator = 0x1cu;

constexpr u32 kSamplesPerCall = 256u;  // what the game's mixer asks for
constexpr u32 kPadding = 64u;          // bit readers look a little past the end
constexpr u32 kQueue = 2u;

std::set<u32> g_blocks;  // everything the running decoder has allocated

u32 zeroed(u32 size, u32 align) {
    const u32 block = mem::heap_alloc(size, align);
    std::memset(mem::host(block), 0, size);
    return block;
}

// ICoreAllocator::Alloc(this, size, name, flags, align, offset) and Free(this, block, size)
void hle_alloc(cpu::Ctx& c) {
    const u32 block = zeroed(std::max<u32>(c.arg(1), 1), std::clamp<u32>(c.arg(4), 16, 4096));
    g_blocks.insert(block);
    c.ret(block);
}
void hle_free(cpu::Ctx& c) {
    if (g_blocks.erase(c.arg(1))) mem::heap_free(c.arg(1));
    c.ret(0);
}
void hle_nothing(cpu::Ctx& c) { c.ret(0); }

struct Functions {
    u32 factory = 0, decode = 0, release = 0, system_instance = 0, system = 0;
    bool ok() const { return factory && decode && release && system_instance; }
};
const Functions& functions() {
    static const Functions f = [] {
        Functions r;
        r.factory = elf::find(EA_CORE "15DecoderRegistry14DecoderFactoryEPvjjPNS1_6SystemE");
        r.decode = elf::find(EA_CORE "17DecoderBaseModule10DecodeImplEPNS1_7DecoderEPNS1_12SampleBufferEi");
        r.release = elf::find(EA_CORE "7Decoder7ReleaseEv");
        r.system_instance = elf::find(EA_CORE "6System10spInstanceE");
        if (!r.ok()) return r;
        const u32 table = mem::data_alloc(4 * 8), allocator = mem::data_alloc(4);
        const u32 nothing = cpu::register_hle("game_codecs::nothing", hle_nothing);
        for (u32 i = 0; i < 8; ++i) mem::w32(table + 4 * i, nothing);
        mem::w32(table + 0x0c, cpu::register_hle("game_codecs::alloc", hle_alloc));
        mem::w32(table + 0x10, cpu::register_hle("game_codecs::free", hle_free));
        mem::w32(allocator, table);
        r.system = mem::data_alloc(kSystemSize);
        std::memset(mem::host(r.system), 0, kSystemSize);
        mem::w32(r.system + kSystemAllocator, allocator);
        return r;
    }();
    return f;
}

u32 description(std::uint8_t codec) {
    switch (codec) {  // as SndPlayerDecoderIndexToGuid
    case 0x12: return elf::find(EA_CORE "11Pcm16BigDec12sDecoderDescE");
    case 0x14: return elf::find(EA_CORE "7Xas1Dec12sDecoderDescE");
    case 0x15: return elf::find(EA_CORE "12EaLayer31Dec12sDecoderDescE");
    case 0x16: return elf::find(EA_CORE "15EaLayer32PcmDec12sDecoderDescE");
    case 0x17: return elf::find(EA_CORE "17EaLayer32SpikeDec12sDecoderDescE");
    case 0x19: return elf::find(EA_CORE "10EaSpeexDec12sDecoderDescE");
    default: return 0;
    }
}

// Lends the decoders our System while one is in use, and frees whatever is left of it afterwards.
class Session {
public:
    Session() : previous_(mem::r32(functions().system_instance)) {
        mem::w32(functions().system_instance, functions().system);
    }
    ~Session() {
        if (decoder && !broken) cpu::call(functions().release, {decoder});
        mem::w32(functions().system_instance, previous_);
        for (const u32 block : g_blocks) mem::heap_free(block);
        g_blocks.clear();
        for (const u32 block : {file, samples, buffer})
            if (block) mem::heap_free(block);
    }
    Session(const Session&) = delete;
    Session& operator=(const Session&) = delete;

    u32 decoder = 0, file = 0, samples = 0, buffer = 0;
    bool broken = false;  // the decoder hit bad memory: do not run it again, not even to release it

private:
    u32 previous_;
};

// As SndPlayer1::SubmitChunk.
void feed(u32 decoder, u32 data, u32 bytes, u32 samples, bool continues) {
    const u32 index = mem::r8(decoder + kDecoderNextFeed);
    const u32 entry = decoder + mem::r32(decoder + kDecoderFeeds) + index * kFeedSize;
    std::memset(mem::host(entry), 0, kFeedSize);
    mem::w32(entry + kFeedData, data);
    mem::w32(entry + kFeedSamples, samples);
    mem::w32(entry + kFeedBytes, bytes);
    mem::w8(entry + kFeedContinues, continues);
    cpu::call(mem::r32(mem::r32(decoder)), {decoder, index});  // FeedEvent
    if (mem::r8(decoder + kDecoderCurrentFeed) == index) mem::w32(decoder + kDecoderStartSample, mem::r32(entry + kFeedStart));
    mem::w8(decoder + kDecoderNextFeed, index + 1 < mem::r8(decoder + kDecoderFeedCount) ? u8(index + 1) : u8(0));
}

}  // namespace

bool available(std::uint8_t codec) { return description(codec) && functions().ok(); }

bool decode_float(const std::uint8_t* data, std::size_t size, sps_decode::Header& header, std::vector<float>& pcm,
                  std::string* error) {
    const auto fail = [&](const char* why) {
        if (error) *error = why;
        return false;
    };
    pcm.clear();
    if (!sps_decode::parse_header(data, size, header, error)) return false;
    if (!available(header.codec)) return fail("the game has no decoder for this codec");
    const u32 channels = header.channels;

    Session s;
    s.file = zeroed(u32(size) + kPadding, 16);
    std::memcpy(mem::host(s.file), data, size);
    s.samples = zeroed(kSamplesPerCall * channels * 4, 16);
    s.buffer = zeroed(kBufferSize, 16);
    mem::w32(s.buffer + kBufferSystem, functions().system);
    mem::w32(s.buffer + kBufferData, s.samples);
    mem::w16(s.buffer + kBufferStride, u16(kSamplesPerCall));
    mem::w8(s.buffer + kBufferChannels, u8(channels));
    s.decoder = cpu::call(functions().factory, {0u, description(header.codec), channels, kQueue, functions().system});
    if (!s.decoder) return fail("the game's decoder did not start");

    std::size_t pos = header.header_bytes;
    bool first = true;
    while (pos + 4 <= size) {
        const std::uint32_t chunk = sps_decode::detail::rd24_be(data + pos + 1);
        if (chunk < 4 || pos + chunk > size) return fail("truncated SPS chunk");
        if (data[pos] == sps_decode::kChunkEnd) break;
        if (data[pos] == sps_decode::kChunkData) {
            if (chunk < 8) return fail("truncated SPS 0x44 data chunk");
            std::uint32_t left = sps_decode::detail::rd32_be(data + pos + 4);
            if (header.sample_count > 0) left = std::min<std::uint32_t>(left, header.sample_count - u32(pcm.size() / channels));
            if (left) feed(s.decoder, s.file + u32(pos) + 8, chunk - 8, left, !first);
            first = false;
            while (left) {
                const u32 want = std::min<u32>(left, kSamplesPerCall);
                u32 got = 0;
                s.broken = !cpu::try_call(functions().decode, {s.decoder, s.buffer, want}, got);
                if (s.broken) return fail("damaged sound data");
                if (got == 0 || got > want) return fail("the game's decoder stopped early");
                const float* out = mem::ptr<float>(s.samples);
                for (u32 i = 0; i < got; ++i)
                    for (u32 c = 0; c < channels; ++c) {
                        const float v = out[c * kSamplesPerCall + i];
                        pcm.push_back(std::isfinite(v) ? std::clamp(v, -1.0f, 1.0f) : 0.0f);  // (damaged data can be anything)
                    }
                left -= got;
            }
        }
        pos += chunk;
    }
    return true;
}

}  // namespace game_codecs
