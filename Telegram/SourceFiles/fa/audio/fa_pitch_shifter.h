/*
This file is part of FAgram Desktop,
the unofficial desktop client based on Telegram Desktop.

For license and copyright information please follow this link:
https://github.com/fagramdesktop/fadesktop/blob/dev/LEGAL
*/
#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
#include <vector>

namespace soundtouch {
class SoundTouch;
} // namespace soundtouch

namespace FA::Audio {

class PitchShifter final {
public:
	// -3 dB headroom trim applied before SoundTouch to prevent clipping.
	static constexpr float kHeadroomGain = 0.707f;

	PitchShifter();
	~PitchShifter();

	PitchShifter(const PitchShifter&) = delete;
	PitchShifter &operator=(const PitchShifter&) = delete;

	// Clears SoundTouch state and any buffered ring-buffer samples.
	void reset();

	// Voice-message streaming path: feeds PCM through SoundTouch at tempo=1.0,
	// rate=1.0 with -3 dB headroom trim, appending all available shifted samples
	// into `output` (variable chunk size).
	void processInt16(
		const int16_t *input,
		size_t frames,
		uint32_t sampleRate,
		uint32_t channels,
		double semitones,
		std::vector<int16_t> &output);

	// Flushes SoundTouch tail samples into `output` and resets internal state.
	void flushInt16(std::vector<int16_t> &output);

	// Real-time call path: thread-safe fixed-frame wrapper backed by a FIFO ring
	// buffer so variable SoundTouch output chunks always satisfy exact 10 ms
	// WebRTC frames. Bypasses cleanly when semitones == 0.0.
	void processRealtimeFrameInt16(
		const int16_t *input,
		size_t frames,
		uint32_t sampleRate,
		uint32_t channels,
		double semitones,
		int16_t *output);

private:
	void ensureConfiguredLocked(
		uint32_t sampleRate,
		uint32_t channels,
		double semitones,
		bool useRingBuffer);
	void resetLocked();
	void drainToVectorLocked(std::vector<int16_t> &output);
	void drainToRingLocked();
	size_t popRingLocked(int16_t *dest, size_t sampleCount);
	void dropRingFramesLocked(size_t frameCount);

	std::mutex _mutex;
	std::unique_ptr<soundtouch::SoundTouch> _st;

	bool _configured = false;
	uint32_t _sampleRate = 0;
	uint32_t _channels = 0;
	double _semitones = 0.0;

	std::vector<float> _floatIn;
	std::vector<float> _floatOut;

	std::vector<int16_t> _ring;
	size_t _ringRead = 0;
	size_t _ringWrite = 0;
	size_t _ringCount = 0;
};

} // namespace FA::Audio
