#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace afterglow::freeze
{
inline constexpr auto freezeId = "freeze";
inline constexpr auto freezeModeId = "freezeToggle";
inline constexpr auto freezeTimeId = "freezeTime";
inline constexpr float freezeTimeMax = 30.0f; // zero means indefinite hold
inline constexpr auto freezeBufferId = "freezeBuffer";
inline constexpr auto freezeSyncId = "freezeSync";
inline constexpr float freezeBufferMin = 20.0f, freezeBufferMax = 1000.0f;
// The existing 0.1 s parameter lattice is reused in sync mode. The raw
// positions are distinct; the musical lengths themselves are exact beats.
struct FreezeNote { float position; double beats; const char* text; };
inline constexpr std::array<FreezeNote, 19> freezeNotes {{
    {0.1f, 0.125, "1/32"}, {0.2f, 1.0/6.0, "1/16T"}, {0.3f, 0.25, "1/16"},
    {0.4f, 1.0/3.0, "1/8T"}, {0.5f, 0.5, "1/8"}, {0.7f, 2.0/3.0, "1/4T"},
    {0.8f, 0.75, "1/8D"}, {1.0f, 1.0, "1/4"}, {1.5f, 1.5, "1/4D"},
    {2.0f, 2.0, "1/2"}, {3.0f, 3.0, "1/2D"},
    {4.0f, -1.0, "1 bar"}, {6.0f, -2.0, "2 bars"}, {8.0f, -3.0, "3 bars"},
    {11.0f, -4.0, "4 bars"}, {15.0f, -5.0, "5 bars"}, {20.0f, -6.0, "6 bars"},
    {25.0f, -7.0, "7 bars"}, {30.0f, -8.0, "8 bars"}
}};
inline const FreezeNote& freezeNoteFor(float position) noexcept
{
    std::size_t best = 0;
    for (std::size_t i = 1; i < freezeNotes.size(); ++i)
        if (std::abs(position - freezeNotes[i].position) < std::abs(position - freezeNotes[best].position)) best = i;
    return freezeNotes[best];
}


// A shared stereo wet-tail hold. No feedback gain changes or IR rebuilds.
// The last second is retained while live; a short overlap joins the loop seam.
// All storage is allocated in prepare(), never in the audio callback.
class WetFreeze
{
public:
    void prepare(double rate)
    {
        const double sr = std::isfinite(rate) ? std::clamp(rate, 1000.0, 768000.0) : 44100.0;
        const auto length = static_cast<std::size_t>(std::round(sr));
        history.assign(length, {});
        overlap = static_cast<std::size_t>(std::round(sr * 0.080));
        minimumAudible = static_cast<std::size_t>(std::round(sr * 0.020));
        sampleRate = sr;
        requestedLength = length;
        resizeSamples = std::max(1, static_cast<int>(std::round(sr * 0.010)));
        invResize = 1.0f / static_cast<float>(resizeSamples);
        fadeSamples = static_cast<int>(std::round(sr * 0.050));
        invFade = 1.0f / static_cast<float>(fadeSamples);
        reset();
    }

    // Logical clear; no large buffer fill on the audio thread.
    void reset() noexcept
    {
        write = valid = audible = 0;
        current = incoming = {};
        resizePosition = 0;
        fadePosition = 0;
        held = false;
    }

    bool isHolding() const noexcept { return held; }

    // Block-rate request; retain the original one-second history even at short
    // loop lengths so a held capture can expand again without new input.
    void setBufferMilliseconds(float milliseconds) noexcept
    {
        if (history.empty()) return;
        const float ms = std::isfinite(milliseconds)
            ? std::clamp(milliseconds, freezeBufferMin, freezeBufferMax) : freezeBufferMax;
        requestedLength = std::clamp(static_cast<std::size_t>(std::round(sampleRate * ms * 0.001)),
                                     std::size_t(8), history.size());
    }

    void process(bool requested, float& left, float& right) noexcept
    {
        if (history.empty()) return;
        if (!held)
        {
            // Capture only after a full window with a meaningful wet signal.
            // An enabled but silent/new instance remains armed, not stuck silent.
            if (requested && valid == history.size() && audible >= minimumAudible)
            {
                held = true;
                current = makeCursor(requestedLength);
            }
            else
            {
                record(left, right);
                return; // exact live bypass (also while waiting for a capture)
            }
        }

        const auto frozen = nextFrozen();
        if (requested) fadePosition = std::min(fadeSamples, fadePosition + 1);
        else fadePosition = std::max(0, fadePosition - 1);
        if (fadePosition == fadeSamples)
        {
            left = frozen.left;
            right = frozen.right;
        }
        else if (fadePosition > 0)
        {
            const float blend = smooth(static_cast<float>(fadePosition) * invFade);
            left += (frozen.left - left) * blend;
            right += (frozen.right - right) * blend;
        }
        if (!requested && fadePosition == 0)
        {
            reset();
            record(left, right); // begin recording the live tail again
        }
    }

private:
    struct Stereo { float left = 0.0f, right = 0.0f; };
    static float smooth(float x) noexcept { return x * x * (3.0f - 2.0f * x); }
    static float safe(float x) noexcept { return std::isfinite(x) ? std::clamp(x, -64.0f, 64.0f) : 0.0f; }
    static bool hasSignal(Stereo x) noexcept
    { return std::max(std::abs(x.left), std::abs(x.right)) >= 0.0001f; }

    void record(float left, float right) noexcept
    {
        if (valid == history.size())
        {
            if (hasSignal(history[write])) --audible;
        }
        else ++valid;
        const Stereo sample { safe(left), safe(right) };
        history[write] = sample;
        if (hasSignal(sample)) ++audible;
        if (++write == history.size()) write = 0;
    }

    Stereo at(std::size_t relative) const noexcept
    {
        const auto index = write + relative;
        return history[index < history.size() ? index : index - history.size()];
    }
    struct Cursor
    {
        std::size_t length = 0, seamOverlap = 0, play = 0;
        float inverseOverlap = 1.0f;
    };
    Cursor makeCursor(std::size_t length) const noexcept
    {
        const auto seamOverlap = std::min(overlap, length / 4);
        return { length, seamOverlap, seamOverlap, 1.0f / static_cast<float>(seamOverlap - 1) };
    }
    Stereo next(Cursor& cursor) noexcept
    {
        const auto start = history.size() - cursor.length;
        auto result = at(start + cursor.play);
        const auto seam = cursor.length - cursor.seamOverlap;
        if (cursor.play >= seam)
        {
            const auto offset = cursor.play - seam;
            const auto head = at(start + offset);
            const float blend = smooth(static_cast<float>(offset) * cursor.inverseOverlap);
            result.left += (head.left - result.left) * blend;
            result.right += (head.right - result.right) * blend;
        }
        if (++cursor.play == cursor.length) cursor.play = cursor.seamOverlap;
        return result;
    }
    Stereo nextFrozen() noexcept
    {
        // Crossfade two read cursors; never rewrite captured audio or change
        // the playback rate. Requests arriving during a fade are coalesced.
        if (resizePosition == 0 && current.length != requestedLength)
        {
            incoming = makeCursor(requestedLength);
            const double phase = static_cast<double>(current.play - current.seamOverlap)
                / static_cast<double>(current.length - current.seamOverlap);
            incoming.play += std::min(incoming.length - incoming.seamOverlap - 1,
                static_cast<std::size_t>(phase * static_cast<double>(incoming.length - incoming.seamOverlap)));
            resizePosition = 1;
        }
        auto result = next(current);
        if (resizePosition != 0)
        {
            const auto target = next(incoming);
            const float blend = smooth(std::min(1.0f, static_cast<float>(resizePosition) * invResize));
            result.left += (target.left - result.left) * blend;
            result.right += (target.right - result.right) * blend;
            if (resizePosition++ >= resizeSamples)
            {
                current = incoming;
                resizePosition = 0;
            }
        }
        return result;
    }

    std::vector<Stereo> history;
    std::size_t write = 0, valid = 0, audible = 0, overlap = 2, minimumAudible = 1, requestedLength = 0;
    Cursor current, incoming;
    double sampleRate = 44100.0;
    int fadePosition = 0, fadeSamples = 1, resizePosition = 0, resizeSamples = 1;
    float invFade = 1.0f, invResize = 1.0f;
    bool held = false;
};

// Sample-clocked hold duration, independent of the capture window and fade.
// The expiry latch prevents a sustained host/MIDI request from recapturing
// while the message thread acknowledges the one-shot release.
class FreezeDuration
{
public:
    void reset() noexcept { elapsed = 0; elapsedBeats = 0.0; expired = false; request = false; }

    void beginBlock(bool requested, float seconds, double rate, std::uint32_t generation,
                    bool sync = false, double bpm = 120.0, double beatsPerBar = 4.0) noexcept
    {
        if (generation != lastGeneration || !requested) reset();
        lastGeneration = generation;
        request = requested;
        const double sr = std::isfinite(rate) ? std::clamp(rate, 1000.0, 768000.0) : 44100.0;
        maximumSamples = static_cast<std::uint32_t>(std::round(sr * freezeTimeMax));
        synced = sync;
        const double musicalLength = std::isfinite(seconds) && seconds > 0.0f ? freezeNoteFor(seconds).beats : 0.0;
        const double barLength = std::isfinite(beatsPerBar) && beatsPerBar > 0.0 ? beatsPerBar : 4.0;
        beatLimit = musicalLength < 0.0 ? -musicalLength * barLength : musicalLength;
        const double tempo = std::isfinite(bpm) && bpm > 0.0 ? std::clamp(bpm, 10.0, 1000.0) : 120.0;
        beatIncrement = tempo / (60.0 * sr);
        limit = std::isfinite(seconds) && seconds > 0.0f
            ? static_cast<std::uint32_t>(std::max(1.0, std::round(sr * std::clamp(static_cast<double>(seconds), 0.1, static_cast<double>(freezeTimeMax))))) : 0;
    }

    // Returns true exactly once per activation. The original WetFreeze handles
    // its existing 50 ms release; waiting for usable history consumes no time.
    bool process(WetFreeze& freeze, float& left, float& right) noexcept
    {
        const bool durationReached = synced ? (beatLimit > 0.0 && elapsedBeats + 1.0e-9 >= beatLimit)
                                            : (limit != 0 && elapsed >= limit);
        const bool justExpired = request && !expired && durationReached;
        if (justExpired) expired = true;
        const bool active = request && !expired;
        freeze.process(active, left, right);
        if (active && freeze.isHolding())
        {
            if (elapsed < maximumSamples) ++elapsed;
            elapsedBeats += beatIncrement;
        }
        return justExpired;
    }

private:
    std::uint32_t elapsed = 0, limit = 0, maximumSamples = 0, lastGeneration = 0;
    double elapsedBeats = 0.0, beatLimit = 0.0, beatIncrement = 0.0;
    bool request = false, expired = false, synced = false;
};
}
