// Exercise the real hooks with synthetic x64 packed APU commands/results.
#include "../src/game_audio.cpp"
#include <array>
#include <iostream>
#include <future>
#include <chrono>

namespace fm {
uint8_t* find_game_base() { return nullptr; }
}

namespace {
using namespace fm;
using Command = std::array<uint8_t, 64>;
using Result = std::array<uint8_t, 80>;
using Audio = std::array<float, 8>;
static_assert(sizeof(uintptr_t) == 8);
int connection;
void* const h = &connection;
std::array<uint8_t, 24> input{};
HRESULT enqueue_hr = S_OK, dequeue_hr = S_OK;
Result completion{};

template<size_t N, class T> void put(std::array<uint8_t, N>& a, size_t offset, T value) {
    std::memcpy(a.data() + offset, &value, sizeof value);
}
template<size_t N, class T> T get(const std::array<uint8_t, N>& a, size_t offset) {
    T value{};
    std::memcpy(&value, a.data() + offset, sizeof value);
    return value;
}
HRESULT fake_enqueue(void*, const uint8_t*, uint32_t*) { return enqueue_hr; }
HRESULT fake_dequeue(void*, uint8_t* result) {
    std::memcpy(result, completion.data(), completion.size());
    return dequeue_hr;
}
Command command(Audio& audio, uint32_t sequence = 1, uint32_t options = 2,
                uint64_t context = 3, uint32_t kind = kProcess) {
    Command c{};
    put(c, 0, kind); put(c, 4, uint32_t{7}); put(c, 8, sequence);
    put(c, 12, options); put(c, 16, context);
    put(c, 36, uint32_t{4}); put(c, 40, uint32_t{24});
    put(c, 44, reinterpret_cast<uintptr_t>(input.data()));
    put(c, 52, uint32_t{32}); put(c, 56, reinterpret_cast<uintptr_t>(audio.data()));
    return c;
}
Result result(const Command& c, HRESULT inner = S_OK, uint32_t frames = 4, uint32_t bytes = 32) {
    Result r{};
    std::memcpy(r.data(), c.data(), 24);
    put(r, 44, inner); put(r, 48, frames); put(r, 52, bytes);
    put(r, 56, get<64, uintptr_t>(c, 56));
    put(r, 68, get<64, uint32_t>(c, 40)); put(r, 72, get<64, uintptr_t>(c, 44));
    return r;
}
HRESULT enqueue(const Command& c) {
    uint32_t total = 0;
    return hooked_enqueue(h, c.data(), &total);
}
HRESULT dequeue(Result r) {
    completion = r;
    Result actual{};
    return hooked_dequeue(h, actual.data());
}
void classify() {
    // Seed a known DJ stream; classification accuracy is separate from completion safety.
    auto& s = g_streams[stream_key(h, 7)];
    if (!s.generation) invalidate(s);
    s.dj = true;
}
struct Fixture {
    Fixture() {
        game_audio_uninstall();
        crc_init();
        g_index.clear(); g_dj_index.clear();
        g_next = fake_enqueue; g_dq_next = fake_dequeue;
        enqueue_hr = dequeue_hr = S_OK;
        g_on = true;
        classify();
    }
    ~Fixture() { game_audio_uninstall(); }
};
Audio sentinel() { Audio a; a.fill(1.0f); return a; }
bool untouched(const Audio& a) { return a == sentinel(); }
bool muted(const Audio& a, size_t n = 8) {
    for (size_t i = 0; i < a.size(); ++i)
        if (a[i] != (i < n ? 0.0f : 1.0f)) return false;
    return true;
}
#define CHECK(expr) do { if (!(expr)) { std::cerr << "FAIL line " << __LINE__ << ": " #expr << '\n'; return false; } } while (0)
bool full_identity() {
    Fixture f;
    auto a = sentinel(), b = sentinel(), c = sentinel();
    auto ca = command(a, 1, 2, 3), cb = command(b, 1, 4, 3), cc = command(c, 1, 2, 5);
    CHECK(enqueue(ca) == S_OK && enqueue(cb) == S_OK && enqueue(cc) == S_OK);
    CHECK(dequeue(result(cc)) == S_OK && untouched(a) && untouched(b) && muted(c));
    CHECK(dequeue(result(cb)) == S_OK && untouched(a) && muted(b));
    dequeue_hr = S_FALSE;
    CHECK(dequeue(result(ca)) == S_FALSE && untouched(a));
    dequeue_hr = S_OK;
    CHECK(dequeue(result(ca)) == S_OK && muted(a));
    return true;
}
bool inner_failure() {
    Fixture f;
    auto a = sentinel(), b = sentinel();
    auto ca = command(a), cb = command(b, 2);
    CHECK(enqueue(ca) == S_OK && enqueue(cb) == S_OK);
    CHECK(dequeue(result(ca, E_FAIL)) == S_OK && untouched(a));
    CHECK(dequeue(result(cb)) == S_OK && untouched(b));
    return true;
}
bool output_guards() {
    Fixture f;
    auto a = sentinel(), b = sentinel();
    auto c = command(a);
    CHECK(enqueue(c) == S_OK);
    CHECK(dequeue(result(c, S_OK, 2, 16)) == S_OK && muted(a, 4));
    for (int bad = 0; bad < 6; ++bad) {
        a = sentinel();
        c = command(a, static_cast<uint32_t>(bad + 2));
        CHECK(enqueue(c) == S_OK);
        auto r = result(c);
        switch (bad) {
            case 0: put(r, 48, uint32_t{5}); break;
            case 1: put(r, 52, uint32_t{36}); break;
            case 2: put(r, 56, reinterpret_cast<uintptr_t>(b.data())); break;
            case 3: put(r, 72, uintptr_t{0}); break;
            case 4: put(r, 68, uint32_t{23}); break;
            case 5: put(r, 52, uint32_t{20}); break;
        }
        CHECK(dequeue(r) == S_OK && untouched(a) && untouched(b));
    }
    return true;
}
bool ambiguous_identity() {
    Fixture f;
    auto a = sentinel(), b = sentinel();
    auto ca = command(a), cb = command(b);
    CHECK(enqueue(ca) == S_OK && enqueue(cb) == S_OK);
    CHECK(dequeue(result(cb)) == S_OK && untouched(a) && untouched(b));
    CHECK(dequeue(result(ca)) == S_OK && untouched(a) && untouched(b));
    return true;
}
bool rejected_enqueue() {
    Fixture f;
    auto a = sentinel(), b = sentinel(), c = sentinel();
    auto ca = command(a), cb = command(b), cc = command(c, 2);
    CHECK(enqueue(ca) == S_OK);
    enqueue_hr = E_FAIL;
    CHECK(enqueue(cb) == E_FAIL);
    enqueue_hr = S_OK;
    classify();
    CHECK(enqueue(cc) == S_OK);
    CHECK(dequeue(result(ca)) == S_OK && untouched(a) && untouched(b));
    CHECK(dequeue(result(cc)) == S_OK && muted(c));
    return true;
}
bool lifecycle(uint32_t kind, HRESULT hr) {
    Fixture f;
    auto a = sentinel(), b = sentinel();
    auto ca = command(a), cb = command(b);
    CHECK(enqueue(ca) == S_OK);
    enqueue_hr = hr;
    CHECK(enqueue(command(a, 99, 0, 0, kind)) == hr);
    enqueue_hr = S_OK;
    classify();
    // Identical full id across generations must never select the new buffer.
    CHECK(enqueue(cb) == S_OK);
    CHECK(dequeue(result(ca)) == S_OK && untouched(a) && untouched(b));
    CHECK(dequeue(result(cb)) == S_OK && untouched(a) && untouched(b));
    return true;
}

// Frozen pre-staging algorithm: write each output frame directly to the ring.
struct ReferenceFeed {
    std::vector<float> ring = std::vector<float>(kRing * 2);
    std::vector<float> work;
    uint64_t written = 0;
    unsigned rate = 0;
    double pos = 1.0;
    float lim = 1.0f;
    bool push(const int16_t* in, size_t frames, unsigned hz, float gain, float boost,
              const float* track_gain = nullptr) {
        if (!frames) return true;
        if (rate != hz) {
            rate = hz;
            pos = 1.0;
            work.assign(6, 0.0f);
        }
        const float k = gain / 32768.0f;
        const size_t old = work.size() / 2;
        work.resize((old + frames) * 2);
        for (size_t f = 0; f < frames; ++f) {
            const float level = track_gain ? track_gain[f] : 1.0f;
            work[(old + f) * 2] = in[f * 2] * k * level;
            work[(old + f) * 2 + 1] = in[f * 2 + 1] * k * level;
        }
        const size_t total = work.size() / 2;
        const double step = (double)hz / 48000;
        const float release = 1.0f - std::exp(-1.0f / (0.08f * 48000.0f));
        while (pos + 2.0 < (double)total) {
            const size_t i = (size_t)pos;
            // Detect inherited invalid indexing before invoking the production algorithm.
            if (i < 1 || i + 2 >= total) return false;
            const float t = (float)(pos - (double)i);
            const size_t w = (size_t)(written % kRing) * 2;
            float out[2];
            for (int c = 0; c < 2; ++c) {
                const float y0 = work[(i - 1) * 2 + c], y1 = work[i * 2 + c],
                            y2 = work[(i + 1) * 2 + c], y3 = work[(i + 2) * 2 + c];
                const float a = -0.5f * y0 + 1.5f * y1 - 1.5f * y2 + 0.5f * y3;
                const float b = y0 - 2.5f * y1 + 2.0f * y2 - 0.5f * y3;
                const float d = -0.5f * y0 + 0.5f * y2;
                out[c] = (((a * t + b) * t + d) * t + y1) * boost;
            }
            const float peak = (std::max)(std::fabs(out[0]), std::fabs(out[1]));
            const float want = peak > 0.95f ? 0.95f / peak : 1.0f;
            lim = want < lim ? want : lim + (want - lim) * release;
            for (int c = 0; c < 2; ++c) ring[w + c] = std::clamp(out[c] * lim, -0.95f, 0.95f);
            ++written;
            pos += step;
        }
        if (total < 3) return false;
        const size_t keep_from = total - 3;
        work.erase(work.begin(), work.begin() + keep_from * 2);
        pos -= (double)keep_from;
        return true;
    }
};
void reset_feed() {
    std::lock_guard<std::mutex> producer(g_producer_mu);
    std::lock_guard<std::mutex> ring(g_ring_mu);
    std::fill(g_ring.begin(), g_ring.end(), 0.0f);
    g_written = g_flush_at = 0;
    g_hand_cursor = 0; g_hand_ms = 0;
    g_in_rate = 0;
    g_in_pos = 1.0;
    g_feed_limiter.reset();
    g_work.clear();
    g_feed_boost = 1.0f;
}
bool feed_reference() {
    Fixture f;
    reset_feed();
    ReferenceFeed ref;
    uint32_t seed = 0x12345678;
    for (unsigned hz : {44100u, 48000u, 96000u}) {
        for (size_t n : {size_t{0}, size_t{1}, size_t{1}, size_t{2}, size_t{3},
                         size_t{127}, size_t{960}, kRing * 3 + 17, size_t{1}, size_t{31}}) {
            std::vector<int16_t> pcm(n * 2);
            for (auto& sample : pcm) {
                seed = seed * 1664525u + 1013904223u;
                sample = static_cast<int16_t>(static_cast<int>(seed >> 16) - 32768);
            }
            const float gain = n % 2 ? 0.8f : 0.25f;
            game_feed_set_boost_db(n % 2 ? 12.0f : -3.0f);
            const auto before = ref.written;
            CHECK(ref.push(pcm.data(), n, hz, gain, g_feed_boost.load()));
            game_feed_push(pcm.data(), n, hz, gain);
            CHECK(g_written == ref.written);
            CHECK(std::memcmp(g_ring.data(), ref.ring.data(), ref.ring.size() * sizeof(float)) == 0);
            for (float sample : g_staged) CHECK(std::fabs(sample) <= 0.950001f);
            CHECK(g_work.size() == ref.work.size());
            if (!ref.work.empty())
                CHECK(std::memcmp(g_work.data(), ref.work.data(), ref.work.size() * sizeof(float)) == 0);
            CHECK(std::memcmp(&g_in_pos, &ref.pos, sizeof(double)) == 0);
            CHECK(std::fabs(g_feed_limiter.gain() - ref.lim) < 1e-7f);
            if (n > kRing) CHECK(ref.written - before > kRing);
            if (n == 960) {
                game_feed_flush();
                ref.rate = 0;
                ref.pos = 1.0;
                ref.work.clear();
                CHECK(g_flush_at == ref.written);
            }
        }
    }
    // A real reader must start at the flush boundary and see only subsequently published PCM.
    game_feed_flush();
    ref.rate = 0;
    ref.pos = 1.0;
    ref.work.clear();
    const uint64_t flush = ref.written;
    std::array<int16_t, 64> pcm{};
    pcm.fill(12345);
    CHECK(ref.push(pcm.data(), pcm.size() / 2, 96000, 1.0f, g_feed_boost.load()));
    game_feed_push(pcm.data(), pcm.size() / 2, 96000, 1.0f);
    CHECK(g_flush_at == flush && g_written == ref.written && g_written >= flush + 4);
    Stream s{};
    s.cursor_set = true;
    s.cursor = flush - 1;
    Audio out{};
    fill(s, out.data(), 4, 2);
    CHECK(s.cursor == flush + 4);
    for (size_t i = 0; i < out.size(); ++i)
        CHECK(std::memcmp(&out[i], &ref.ring[(flush * 2 + i) % (kRing * 2)], sizeof(float)) == 0);
    return true;
}
bool feed_keeps_leveler_gain_in_float_until_final_limit() {
    Fixture f;
    reset_feed();
    ReferenceFeed ref;
    constexpr size_t frames = 960;
    std::vector<int16_t> pcm(frames * 2);
    std::vector<float> track_gain(frames);
    for (size_t i = 0; i < frames; ++i) {
        pcm[i * 2] = pcm[i * 2 + 1] = 30000;
        track_gain[i] = 1.75f + 0.10f * (float)i / (float)(frames - 1);
    }
    constexpr float volume = 0.80f;
    game_feed_set_boost_db(6.0f);
    CHECK(ref.push(pcm.data(), frames, 48000, volume, g_feed_boost.load(), track_gain.data()));
    game_feed_push(pcm.data(), frames, 48000, volume, track_gain.data());
    CHECK(g_written == ref.written);
    CHECK(std::memcmp(g_ring.data(), ref.ring.data(), ref.ring.size() * sizeof(float)) == 0);
    CHECK(std::memcmp(g_work.data(), ref.work.data(), ref.work.size() * sizeof(float)) == 0);
    float staged_peak = 0.0f;
    for (size_t i = 0; i < g_staged.size(); ++i) staged_peak = (std::max)(staged_peak, std::fabs(g_staged[i]));
    CHECK(staged_peak <= 0.950001f);
    float preboost_peak = 0.0f;
    for (float sample : g_work) preboost_peak = (std::max)(preboost_peak, std::fabs(sample));
    CHECK(preboost_peak > 1.0f); // proves the Leveler envelope stayed float instead of saturating to int16
    return true;
}
bool feed_limiter_resets_at_track_boundary() {
    Fixture f;
    reset_feed();
    std::vector<int16_t> pcm(960 * 2, 32767);
    game_feed_set_boost_db(6.0f);
    game_feed_set_track("loud first track");
    game_feed_push(pcm.data(), 960, 48000, 1.0f);
    CHECK(g_feed_limiter.gain() < 0.99f);
    game_feed_set_track("next track");
    CHECK(std::fabs(g_feed_limiter.gain() - 1.0f) < 1e-7f);
    CHECK(g_feed_track == "next track");
    return true;
}
bool no_output_avoids_reader_lock() {
    Fixture f;
    reset_feed();
    int16_t pcm[2]{123, -123};
    // At 96 kHz, the first one-frame push emits one output, the next emits none.
    game_feed_push(pcm, 1, 96000, 1.0f);
    const uint64_t before = g_written;
    std::unique_lock<std::mutex> reader(g_ring_mu);
    auto producer = std::async(std::launch::async, [&] {
        game_feed_push(pcm, 1, 96000, 1.0f);
    });
    const bool completed = producer.wait_for(std::chrono::seconds(2)) == std::future_status::ready;
    reader.unlock(); // Always unblock the old implementation before joining.
    producer.get();
    CHECK(completed && g_written == before);
    return true;
}
bool adaptive_refill_recovery() {
    Fixture f;
    reset_feed();
    g_custom_playing = true;
    Stream normal{};
    Audio out{};
    {
        std::lock_guard<std::mutex> ring(g_ring_mu);
        g_written = kLead + 10;
    }
    fill(normal, out.data(), 4, 2);
    CHECK(normal.cursor == 14 && !normal.refill && normal.recovery_lead == 0);

    Stream s{};
    s.cursor_set = true;
    s.cursor = 0;
    {
        std::lock_guard<std::mutex> ring(g_ring_mu);
        g_written = 2; // Two frames remain when the game requests four.
    }
    fill(s, out.data(), 4, 2);
    CHECK(s.refill && s.cursor == 2 && s.recovery_lead == kRecoveryLead);

    // Do not restart at the old 175 ms half-lead threshold: wait for the full recovery target.
    {
        std::lock_guard<std::mutex> ring(g_ring_mu);
        g_written = s.cursor + s.recovery_lead - 1;
    }
    fill(s, out.data(), 4, 2);
    CHECK(s.refill && s.cursor == 2);
    {
        std::lock_guard<std::mutex> ring(g_ring_mu);
        ++g_written;
    }
    fill(s, out.data(), 4, 2);
    CHECK(!s.refill && s.cursor == 6);

    // A second underrun grows the cushion, but never beyond the safe 2 s ring age.
    {
        std::lock_guard<std::mutex> ring(g_ring_mu);
        g_written = s.cursor + 1;
    }
    fill(s, out.data(), 4, 2);
    const uint64_t grown = kRecoveryLead + kRecoveryLead / 2;
    CHECK(s.refill && s.recovery_lead == grown);
    for (int i = 0; i < 8; ++i) note_underrun(s, kLead);
    CHECK(s.recovery_lead == kMaxRecoveryLead);

    // Sustained clean playback gently returns the policy to the low-latency normal lead.
    s.recovery_lead = grown;
    s.stable_frames = 0;
    s.refill = false;
    note_stable_playback(s, static_cast<uint32_t>(kStableRecoveryFrames), kLead);
    CHECK(s.recovery_lead == (std::max)(kLead, grown * 3 / 4));
    for (int i = 0; i < 8; ++i)
        note_stable_playback(s, static_cast<uint32_t>(kStableRecoveryFrames), kLead);
    CHECK(s.recovery_lead == 0 && s.stable_frames == 0);

    // Live sources retain their 800 ms normal cushion after a recovery as well.
    s.recovery_lead = 0;
    note_underrun(s, kLeadLive);
    CHECK(s.recovery_lead == kLeadLive);
    note_stable_playback(s, static_cast<uint32_t>(kStableRecoveryFrames), kLeadLive);
    CHECK(s.recovery_lead == 0);
    g_custom_playing = false;
    return true;
}
bool handoff_preserves_position() {
    Fixture f;
    reset_feed();
    game_feed_set_live(false);
    g_custom_playing = true;
    Audio out{};
    Stream old{}, next{};
    g_written = kLead + 100;
    fill(old, out.data(), 4, 2);
    const auto cursor = old.cursor;
    CHECK(cursor == 104 && g_hand_cursor == cursor);
    g_written += kLead;
    CHECK(game_feed_hand_depth() == static_cast<long long>(g_written - cursor));
    // Concurrent readers keep their normal lead; only a genuine gap transfers the cursor.
    g_hand_ms = GetTickCount64();
    Stream simultaneous{};
    fill(simultaneous, out.data(), 4, 2);
    CHECK(simultaneous.cursor == g_written - kLead + 4);
    g_hand_cursor = cursor;
    g_hand_ms = GetTickCount64() - 100;
    fill(next, out.data(), 4, 2);
    CHECK(next.cursor == cursor + 4);
    game_feed_flush();
    CHECK(game_feed_hand_depth() == -1);
    Stream after_skip{};
    g_written += kLead + 16;
    fill(after_skip, out.data(), 4, 2);
    CHECK(after_skip.cursor == g_flush_at + 20);
    game_feed_set_live(true);
    CHECK(game_feed_hand_depth() == -1);
    game_feed_set_live(false);
    g_custom_playing = false;
    return true;
}
bool flush_during_refill() {
    Fixture f;
    reset_feed();
    game_feed_set_live(false);
    auto& s = g_streams[stream_key(h, 7)];
    const auto generation = s.generation;
    s.cursor_set = true;
    s.refill = true;
    s.recovery_lead = kMaxRecoveryLead;
    s.stable_frames = 123;
    s.short_frames = 456;
    g_written = kLead;
    game_feed_flush();
    CHECK(s.cursor_set && s.cursor == g_flush_at && !s.refill && !s.recovery_lead && !s.stable_frames && !s.short_frames);
    CHECK(s.generation == generation && s.dj && g_flush_at == kLead);
    g_custom_playing = true;
    Audio out{};
    fill(s, out.data(), 4, 2);
    CHECK(s.awaiting_flush_pcm && !s.refill && !s.recovery_lead && !s.short_frames);
    g_written += kLead + 8;
    for (uint64_t i = g_flush_at; i < g_written; ++i)
        g_ring[(i % kRing) * 2] = g_ring[(i % kRing) * 2 + 1] = 0.25f;
    fill(s, out.data(), 4, 2);
    CHECK(s.cursor == g_flush_at + 4 && !s.refill && !s.awaiting_flush_pcm);
    for (float v : out) CHECK(v == 0.25f);
    s.cursor = g_written;
    fill(s, out.data(), 4, 2);
    CHECK(s.refill && s.recovery_lead == kRecoveryLead);
    // A genuinely stalled startup also recovers once the quiet deadline expires.
    game_feed_flush();
    g_quiet_until = 0;
    fill(s, out.data(), 4, 2);
    CHECK(!s.awaiting_flush_pcm && s.refill && s.recovery_lead == kRecoveryLead);
    g_custom_playing = false;
    return true;
}
bool max_recovery_overshoot() {
    Fixture f;
    reset_feed();
    Stream s{};
    s.cursor_set = true;
    s.refill = true;
    s.recovery_lead = kMaxRecoveryLead;
    Audio out{};
    g_written = kMaxRecoveryLead - 1;
    fill(s, out.data(), 4, 2);
    CHECK(s.refill && s.cursor == 0);
    g_written += 100;
    fill(s, out.data(), 4, 2);
    CHECK(!s.refill && s.cursor == 4);
    fill(s, out.data(), 4, 2);
    CHECK(s.cursor == 8);
    // The producer must continue above the default 700 ms target during recovery.
    s.custom = true; s.last_ms = GetTickCount64();
    g_streams[stream_key(h, 99)] = s;
    g_written = s.cursor + kRate * 7 / 10;
    CHECK(game_feed_needed() == (long long)(kMaxRecoveryLead + 2400 - kRate * 7 / 10));
    g_written = s.cursor + kMaxRecoveryLead + 2400;
    CHECK(game_feed_needed() == 0);
    g_streams.erase(stream_key(h, 99));
    // A genuinely overwritten cursor must jump to retained PCM, not normal lead.
    s.refill = true;
    g_written = s.cursor + kRing + 1;
    fill(s, out.data(), 4, 2);
    CHECK(!s.refill && s.cursor == g_written - kMaxRecoveryLead + 4);
    return true;
}
bool flush_discards_resampler_history() {
    Fixture f;
    reset_feed();
    for (unsigned hz : {44100u, 48000u, 96000u}) {
        std::vector<int16_t> loud(960 * 2, 32767), silence(64 * 2, 0);
        game_feed_set_boost_db(6.0f);
        game_feed_push(loud.data(), 960, hz, 1.0f);
        const float limiter_gain = g_feed_limiter.gain();
        const float boost = g_feed_boost.load();
        CHECK(limiter_gain < 0.99f);
        game_feed_flush();
        CHECK(g_feed_limiter.gain() == limiter_gain && g_feed_boost.load() == boost);
        CHECK(g_work.empty() && g_staged.empty() && g_in_rate == 0 && g_in_pos == 1.0);
        game_feed_push(silence.data(), 64, hz, 1.0f);
        CHECK(g_written > g_flush_at);
        for (uint64_t i = g_flush_at; i < g_written; ++i) {
            CHECK(g_ring[(i % kRing) * 2] == 0.0f);
            CHECK(g_ring[(i % kRing) * 2 + 1] == 0.0f);
        }
    }
    return true;
}
}

bool limiter_telemetry_window() {
    fm::g_feed_stats_ms = 100;
    if (fm::feed_stats_due(10099) || !fm::feed_stats_due(10100)) return false;
    fm::g_feed_limiter.reset();
    float l = 2.0f, r = 2.0f;
    fm::g_feed_limiter.process_frame(l, r);
    for (int i = 0; i < 48000; ++i) {
        l = r = 0.0f;
        fm::g_feed_limiter.process_frame(l, r);
    }
    const auto stats = fm::g_feed_limiter.take_stats();
    const bool ok = stats.frames == 48001 && stats.max_input_peak >= 2.0f &&
                    stats.max_reduction_db() > 0.1 && !fm::g_feed_limiter.take_stats().frames;
    fm::g_feed_limiter.reset();
    fm::g_feed_stats_ms = 0;
    return ok;
}

int main() {
    int failures = 0;
    auto run = [&](const char* name, bool pass) {
        std::cout << name << ": " << (pass ? "PASS" : "FAIL") << '\n';
        failures += !pass;
    };
    run("complete identity and S_FALSE", full_identity());
    run("inner HRESULT", inner_failure());
    run("partial output and invalid metadata", output_guards());
    run("ambiguous full identity", ambiguous_identity());
    run("failed enqueue", rejected_enqueue());
    for (auto kind : {fm::kActivate, fm::kDeactivate, fm::kReset}) {
        run("successful lifecycle boundary", lifecycle(kind, S_OK));
        run("failed lifecycle boundary", lifecycle(kind, E_FAIL));
    }
    run("bit-exact ring DSP, wrap, oversized batch and flush", feed_reference());
    run("per-frame Leveler gain stays float until final feed limiter", feed_keeps_leveler_gain_in_float_until_final_limit());
    run("feed limiter resets at a new track boundary", feed_limiter_resets_at_track_boundary());
    run("limiter telemetry aggregates excursions across reporting window", limiter_telemetry_window());
    run("zero-output producer avoids reader lock", no_output_avoids_reader_lock());
    run("adaptive underrun refill, bounded growth and stable decay", adaptive_refill_recovery());
    run("native song handoff keeps the exact cursor; seek and live reset it", handoff_preserves_position());
    run("flush resets stream recovery without losing classification", flush_during_refill());
    run("max recovery overshoot retains cushion", max_recovery_overshoot());
    run("flush discards interpolation history but preserves gain", flush_discards_resampler_history());
    return failures ? 1 : 0;
}
