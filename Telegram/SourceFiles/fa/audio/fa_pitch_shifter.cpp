/*
This file is part of FAgram Desktop,
the unofficial desktop client based on Telegram Desktop.

For license and copyright information please follow this link:
https://github.com/fagramdesktop/fadesktop/blob/dev/LEGAL
*/
#include "fa/audio/fa_pitch_shifter.h"

#include <SoundTouch.h>

#include <algorithm>
#include <cmath>
#include <cstring>

namespace FA::Audio {
namespace {

constexpr auto kMaxSupportedSampleRate = uint32_t(192000);
constexpr auto kMaxSupportedChannels = uint32_t(32);
constexpr auto kDrainChunkFrames = size_t(1024);
constexpr auto kInt16ToFloatScale = PitchShifter::kHeadroomGain / 32768.0f;
constexpr auto kFloatToInt16Scale = 32767.0f;

[[nodiscard]] inline bool IsPitchActive(double semitones) {
	return std::abs(semitones) >= 1e-6;
}

[[nodiscard]] inline int16_t FloatToInt16(float value) {
	const auto scaled = std::lround(value * kFloatToInt16Scale);
	return static_cast<int16_t>(std::clamp(scaled, -32768L, 32767L));
}

[[nodiscard]] inline bool AreParamsSupported(
		uint32_t sampleRate,
		uint32_t channels) {
	return sampleRate > 0
		&& sampleRate <= kMaxSupportedSampleRate
		&& channels > 0
		&& channels <= kMaxSupportedChannels;
}

} // namespace

PitchShifter::PitchShifter()
: _st(std::make_unique<soundtouch::SoundTouch>()) {
}

PitchShifter::~PitchShifter() = default;

void PitchShifter::reset() {
	std::lock_guard<std::mutex> lock(_mutex);
	resetLocked();
}

void PitchShifter::resetLocked() {
	_st->clear();
	_configured = false;
	_sampleRate = 0;
	_channels = 0;
	_semitones = 0.0;
	_ringRead = 0;
	_ringWrite = 0;
	_ringCount = 0;
}

void PitchShifter::ensureConfiguredLocked(
		uint32_t sampleRate,
		uint32_t channels,
		double semitones,
		bool useRingBuffer) {
	if (!_configured
		|| _sampleRate != sampleRate
		|| _channels != channels) {
		_st->clear();
		_st->setSampleRate(sampleRate);
		_st->setChannels(channels);
		_st->setTempo(1.0);
		_st->setRate(1.0);
		_st->setPitchSemiTones(semitones);
		_st->setSetting(SETTING_USE_AA_FILTER, 1);
		_st->setSetting(SETTING_USE_QUICKSEEK, 0);
		_st->setSetting(SETTING_SEQUENCE_MS, 40);
		_st->setSetting(SETTING_SEEKWINDOW_MS, 15);
		_st->setSetting(SETTING_OVERLAP_MS, 8);

		_sampleRate = sampleRate;
		_channels = channels;
		_semitones = semitones;
		_configured = true;

		if (useRingBuffer) {
			// Allocate at least 1 second of ring buffer capacity so variable
			// SoundTouch output bursts never reallocate on the real-time thread.
			const auto minCapacity = (std::max)<size_t>(
				size_t(sampleRate) * channels,
				size_t(48000) * 2);
			if (_ring.size() < minCapacity) {
				_ring.resize(minCapacity);
			}
		}
		_ringRead = 0;
		_ringWrite = 0;
		_ringCount = 0;

		const auto chunkSamples = kDrainChunkFrames * channels;
		if (_floatOut.size() < chunkSamples) {
			_floatOut.resize(chunkSamples);
		}
	} else if (useRingBuffer && _ring.empty()) {
		const auto minCapacity = (std::max)<size_t>(
			size_t(sampleRate) * channels,
			size_t(48000) * 2);
		_ring.resize(minCapacity);
		_ringRead = 0;
		_ringWrite = 0;
		_ringCount = 0;
	} else if (std::abs(_semitones - semitones) >= 1e-6) {
		_st->setTempo(1.0);
		_st->setRate(1.0);
		_st->setPitchSemiTones(semitones);
		_semitones = semitones;
	}
}

void PitchShifter::drainToVectorLocked(std::vector<int16_t> &output) {
	if (_channels == 0) {
		return;
	}
	const auto chunkSamples = kDrainChunkFrames * _channels;
	if (_floatOut.size() < chunkSamples) {
		_floatOut.resize(chunkSamples);
	}
	while (true) {
		const auto receivedFrames = _st->receiveSamples(
			_floatOut.data(),
			static_cast<unsigned int>(kDrainChunkFrames));
		if (receivedFrames == 0) {
			break;
		}
		const auto receivedSamples = size_t(receivedFrames) * _channels;
		const auto oldSize = output.size();
		output.resize(oldSize + receivedSamples);
		for (size_t i = 0; i < receivedSamples; ++i) {
			output[oldSize + i] = FloatToInt16(_floatOut[i]);
		}
	}
}

size_t PitchShifter::popRingLocked(int16_t *dest, size_t sampleCount) {
	if (_ring.empty() || sampleCount == 0 || _ringCount == 0) {
		return 0;
	}
	const auto capacity = _ring.size();
	const auto toRead = (std::min)(sampleCount, _ringCount);
	const auto firstPart = (std::min)(toRead, capacity - _ringRead);
	std::memcpy(
		dest,
		_ring.data() + _ringRead,
		firstPart * sizeof(int16_t));
	const auto secondPart = toRead - firstPart;
	if (secondPart > 0) {
		std::memcpy(
			dest + firstPart,
			_ring.data(),
			secondPart * sizeof(int16_t));
	}
	_ringRead = (_ringRead + toRead) % capacity;
	_ringCount -= toRead;
	return toRead;
}

void PitchShifter::dropRingFramesLocked(size_t frameCount) {
	if (_channels == 0 || _ring.empty() || frameCount == 0) {
		return;
	}
	const auto dropSamples = (std::min)(frameCount * _channels, _ringCount);
	const auto alignedDrop = (dropSamples / _channels) * _channels;
	_ringRead = (_ringRead + alignedDrop) % _ring.size();
	_ringCount -= alignedDrop;
}

void PitchShifter::drainToRingLocked() {
	if (_channels == 0) {
		return;
	}
	const auto chunkSamples = kDrainChunkFrames * _channels;
	if (_floatOut.size() < chunkSamples) {
		_floatOut.resize(chunkSamples);
	}
	while (true) {
		const auto receivedFrames = _st->receiveSamples(
			_floatOut.data(),
			static_cast<unsigned int>(kDrainChunkFrames));
		if (receivedFrames == 0) {
			break;
		}
		const auto receivedSamples = size_t(receivedFrames) * _channels;
		const auto capacity = _ring.size();
		if (capacity == 0) {
			break;
		}
		// Write directly into the circular buffer without allocating.
		if (_ringCount + receivedSamples > capacity) {
			const auto overflow = (_ringCount + receivedSamples) - capacity;
			const auto dropFrames = (overflow + _channels - 1) / _channels;
			dropRingFramesLocked(dropFrames);
		}
		for (size_t i = 0; i < receivedSamples; ++i) {
			_ring[_ringWrite] = FloatToInt16(_floatOut[i]);
			++_ringWrite;
			if (_ringWrite == capacity) {
				_ringWrite = 0;
			}
		}
		_ringCount += receivedSamples;
	}
}

void PitchShifter::processInt16(
		const int16_t *input,
		size_t frames,
		uint32_t sampleRate,
		uint32_t channels,
		double semitones,
		std::vector<int16_t> &output) {
	output.clear();
	if (!input || frames == 0) {
		return;
	}
	const auto totalSamples = frames * size_t(channels);
	if (!AreParamsSupported(sampleRate, channels) || !IsPitchActive(semitones)) {
		std::lock_guard<std::mutex> lock(_mutex);
		if (_configured) {
			resetLocked();
		}
		output.assign(input, input + totalSamples);
		return;
	}

	std::lock_guard<std::mutex> lock(_mutex);
	ensureConfiguredLocked(sampleRate, channels, semitones, false);

	if (_floatIn.size() < totalSamples) {
		_floatIn.resize(totalSamples);
	}
	for (size_t i = 0; i < totalSamples; ++i) {
		_floatIn[i] = static_cast<float>(input[i]) * kInt16ToFloatScale;
	}
	_st->putSamples(_floatIn.data(), static_cast<unsigned int>(frames));
	drainToVectorLocked(output);
}

void PitchShifter::flushInt16(std::vector<int16_t> &output) {
	output.clear();
	std::lock_guard<std::mutex> lock(_mutex);
	if (!_configured || _channels == 0) {
		return;
	}
	_st->flush();
	drainToVectorLocked(output);
	resetLocked();
}

void PitchShifter::processRealtimeFrameInt16(
		const int16_t *input,
		size_t frames,
		uint32_t sampleRate,
		uint32_t channels,
		double semitones,
		int16_t *output) {
	if (!input || !output || frames == 0 || channels == 0) {
		return;
	}
	const auto totalSamples = frames * size_t(channels);
	if (!AreParamsSupported(sampleRate, channels) || !IsPitchActive(semitones)) {
		std::lock_guard<std::mutex> lock(_mutex);
		if (_configured || _ringCount > 0) {
			resetLocked();
		}
		if (output != input) {
			std::memcpy(output, input, totalSamples * sizeof(int16_t));
		}
		return;
	}

	std::lock_guard<std::mutex> lock(_mutex);
	ensureConfiguredLocked(sampleRate, channels, semitones, true);

	if (_floatIn.size() < totalSamples) {
		_floatIn.resize(totalSamples);
	}
	for (size_t i = 0; i < totalSamples; ++i) {
		_floatIn[i] = static_cast<float>(input[i]) * kInt16ToFloatScale;
	}
	_st->putSamples(_floatIn.data(), static_cast<unsigned int>(frames));
	drainToRingLocked();

	// Keep real-time latency bounded (max 250 ms queued).
	const auto maxQueuedFrames = (std::max)<size_t>(size_t(sampleRate) / 4, frames);
	const auto maxQueuedSamples = maxQueuedFrames * channels;
	if (_ringCount > maxQueuedSamples) {
		const auto excessSamples = _ringCount - maxQueuedSamples;
		const auto excessFrames = (excessSamples + channels - 1) / channels;
		dropRingFramesLocked(excessFrames);
	}

	const auto readSamples = popRingLocked(output, totalSamples);
	if (readSamples < totalSamples) {
		std::memset(
			output + readSamples,
			0,
			(totalSamples - readSamples) * sizeof(int16_t));
	}
}

} // namespace FA::Audio
