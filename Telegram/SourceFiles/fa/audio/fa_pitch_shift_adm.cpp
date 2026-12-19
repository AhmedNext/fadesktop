/*
This file is part of FAgram Desktop,
the unofficial desktop client based on Telegram Desktop.

For license and copyright information please follow this link:
https://github.com/fagramdesktop/fadesktop/blob/dev/LEGAL
*/
#include "fa/audio/fa_pitch_shift_adm.h"

#include "fa/audio/fa_pitch_shifter.h"
#include "fa/settings/fa_settings.h"

#include <api/make_ref_counted.h>
#include <modules/audio_device/include/audio_device.h>

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <utility>
#include <vector>

namespace FA::Audio {
namespace {

class PitchShiftAudioTransport final : public webrtc::AudioTransport {
public:
	PitchShiftAudioTransport() = default;
	~PitchShiftAudioTransport() override = default;

	void setTarget(webrtc::AudioTransport *target) {
		std::lock_guard<std::mutex> lock(_targetMutex);
		_target = target;
	}

	void resetPitchShifter() {
		_pitchShifter.reset();
	}

	int32_t RecordedDataIsAvailable(
			const void *audioSamples,
			size_t nSamples,
			size_t nBytesPerSample,
			size_t nChannels,
			uint32_t samplesPerSec,
			uint32_t totalDelayMS,
			int32_t clockDrift,
			uint32_t currentMicLevel,
			bool keyPressed,
			uint32_t &newMicLevel) override {
		return RecordedDataIsAvailable(
			audioSamples,
			nSamples,
			nBytesPerSample,
			nChannels,
			samplesPerSec,
			totalDelayMS,
			clockDrift,
			currentMicLevel,
			keyPressed,
			newMicLevel,
			absl::nullopt);
	}

	int32_t RecordedDataIsAvailable(
			const void *audioSamples,
			size_t nSamples,
			size_t nBytesPerSample,
			size_t nChannels,
			uint32_t samplesPerSec,
			uint32_t totalDelayMS,
			int32_t clockDrift,
			uint32_t currentMicLevel,
			bool keyPressed,
			uint32_t &newMicLevel,
			absl::optional<int64_t> estimatedCaptureTimeNS) override {
		std::lock_guard<std::mutex> lock(_targetMutex);
		if (!_target) {
			return 0;
		}
		const auto expectedFrameBytes = nChannels * sizeof(int16_t);
		const auto semitones = FASettings::FASettings::getInstance()
			.voicePitchSemitones();
		if (std::abs(semitones) < 1e-6
			|| !audioSamples
			|| nSamples == 0
			|| nChannels == 0
			|| samplesPerSec == 0
			|| nBytesPerSample != expectedFrameBytes) {
			if (std::abs(semitones) < 1e-6) {
				_pitchShifter.reset();
			}
			return _target->RecordedDataIsAvailable(
				audioSamples,
				nSamples,
				nBytesPerSample,
				nChannels,
				samplesPerSec,
				totalDelayMS,
				clockDrift,
				currentMicLevel,
				keyPressed,
				newMicLevel,
				estimatedCaptureTimeNS);
		}

		const auto totalSamples = nSamples * nChannels;
		if (_outputBuffer.size() < totalSamples) {
			_outputBuffer.resize(totalSamples);
		}
		_pitchShifter.processRealtimeFrameInt16(
			static_cast<const int16_t*>(audioSamples),
			nSamples,
			samplesPerSec,
			static_cast<uint32_t>(nChannels),
			semitones,
			_outputBuffer.data());

		return _target->RecordedDataIsAvailable(
			_outputBuffer.data(),
			nSamples,
			nBytesPerSample,
			nChannels,
			samplesPerSec,
			totalDelayMS,
			clockDrift,
			currentMicLevel,
			keyPressed,
			newMicLevel,
			estimatedCaptureTimeNS);
	}

	int32_t NeedMorePlayData(
			size_t nSamples,
			size_t nBytesPerSample,
			size_t nChannels,
			uint32_t samplesPerSec,
			void *audioSamples,
			size_t &nSamplesOut,
			int64_t *elapsed_time_ms,
			int64_t *ntp_time_ms) override {
		std::lock_guard<std::mutex> lock(_targetMutex);
		if (!_target) {
			nSamplesOut = 0;
			return 0;
		}
		// Keep incoming remote audio completely untouched.
		return _target->NeedMorePlayData(
			nSamples,
			nBytesPerSample,
			nChannels,
			samplesPerSec,
			audioSamples,
			nSamplesOut,
			elapsed_time_ms,
			ntp_time_ms);
	}

	void PullRenderData(
			int bits_per_sample,
			int sample_rate,
			size_t number_of_channels,
			size_t number_of_frames,
			void *audio_data,
			int64_t *elapsed_time_ms,
			int64_t *ntp_time_ms) override {
		std::lock_guard<std::mutex> lock(_targetMutex);
		if (!_target) {
			return;
		}
		_target->PullRenderData(
			bits_per_sample,
			sample_rate,
			number_of_channels,
			number_of_frames,
			audio_data,
			elapsed_time_ms,
			ntp_time_ms);
	}

private:
	std::mutex _targetMutex;
	webrtc::AudioTransport *_target = nullptr;
	PitchShifter _pitchShifter;
	std::vector<int16_t> _outputBuffer;
};

class PitchShiftAudioDeviceModule : public webrtc::AudioDeviceModule {
public:
	explicit PitchShiftAudioDeviceModule(Webrtc::AudioDeviceModulePtr inner)
	: _inner(std::move(inner)) {
	}

	~PitchShiftAudioDeviceModule() override {
		if (_inner) {
			_inner->RegisterAudioCallback(nullptr);
		}
		_transport.setTarget(nullptr);
	}

	int32_t ActiveAudioLayer(AudioLayer *audioLayer) const override {
		return _inner->ActiveAudioLayer(audioLayer);
	}

	int32_t RegisterAudioCallback(
			webrtc::AudioTransport *audioCallback) override {
		if (audioCallback) {
			_transport.setTarget(audioCallback);
			const auto result = _inner->RegisterAudioCallback(&_transport);
			if (result != 0) {
				_transport.setTarget(nullptr);
			}
			return result;
		}
		const auto result = _inner->RegisterAudioCallback(nullptr);
		_transport.setTarget(nullptr);
		return result;
	}

	int32_t Init() override {
		return _inner->Init();
	}

	int32_t Terminate() override {
		_transport.resetPitchShifter();
		return _inner->Terminate();
	}

	bool Initialized() const override {
		return _inner->Initialized();
	}

	int16_t PlayoutDevices() override {
		return _inner->PlayoutDevices();
	}

	int16_t RecordingDevices() override {
		return _inner->RecordingDevices();
	}

	int32_t PlayoutDeviceName(
			uint16_t index,
			char name[webrtc::kAdmMaxDeviceNameSize],
			char guid[webrtc::kAdmMaxGuidSize]) override {
		return _inner->PlayoutDeviceName(index, name, guid);
	}

	int32_t RecordingDeviceName(
			uint16_t index,
			char name[webrtc::kAdmMaxDeviceNameSize],
			char guid[webrtc::kAdmMaxGuidSize]) override {
		return _inner->RecordingDeviceName(index, name, guid);
	}

	int32_t SetPlayoutDevice(uint16_t index) override {
		return _inner->SetPlayoutDevice(index);
	}

	int32_t SetPlayoutDevice(WindowsDeviceType device) override {
		return _inner->SetPlayoutDevice(device);
	}

	int32_t SetRecordingDevice(uint16_t index) override {
		_transport.resetPitchShifter();
		return _inner->SetRecordingDevice(index);
	}

	int32_t SetRecordingDevice(WindowsDeviceType device) override {
		_transport.resetPitchShifter();
		return _inner->SetRecordingDevice(device);
	}

	int32_t PlayoutIsAvailable(bool *available) override {
		return _inner->PlayoutIsAvailable(available);
	}

	int32_t InitPlayout() override {
		return _inner->InitPlayout();
	}

	bool PlayoutIsInitialized() const override {
		return _inner->PlayoutIsInitialized();
	}

	int32_t RecordingIsAvailable(bool *available) override {
		return _inner->RecordingIsAvailable(available);
	}

	int32_t InitRecording() override {
		_transport.resetPitchShifter();
		return _inner->InitRecording();
	}

	bool RecordingIsInitialized() const override {
		return _inner->RecordingIsInitialized();
	}

	int32_t StartPlayout() override {
		return _inner->StartPlayout();
	}

	int32_t StopPlayout() override {
		return _inner->StopPlayout();
	}

	bool Playing() const override {
		return _inner->Playing();
	}

	int32_t StartRecording() override {
		_transport.resetPitchShifter();
		return _inner->StartRecording();
	}

	int32_t StopRecording() override {
		const auto result = _inner->StopRecording();
		_transport.resetPitchShifter();
		return result;
	}

	bool Recording() const override {
		return _inner->Recording();
	}

	int32_t InitSpeaker() override {
		return _inner->InitSpeaker();
	}

	bool SpeakerIsInitialized() const override {
		return _inner->SpeakerIsInitialized();
	}

	int32_t InitMicrophone() override {
		return _inner->InitMicrophone();
	}

	bool MicrophoneIsInitialized() const override {
		return _inner->MicrophoneIsInitialized();
	}

	int32_t SpeakerVolumeIsAvailable(bool *available) override {
		return _inner->SpeakerVolumeIsAvailable(available);
	}

	int32_t SetSpeakerVolume(uint32_t volume) override {
		return _inner->SetSpeakerVolume(volume);
	}

	int32_t SpeakerVolume(uint32_t *volume) const override {
		return _inner->SpeakerVolume(volume);
	}

	int32_t MaxSpeakerVolume(uint32_t *maxVolume) const override {
		return _inner->MaxSpeakerVolume(maxVolume);
	}

	int32_t MinSpeakerVolume(uint32_t *minVolume) const override {
		return _inner->MinSpeakerVolume(minVolume);
	}

	int32_t MicrophoneVolumeIsAvailable(bool *available) override {
		return _inner->MicrophoneVolumeIsAvailable(available);
	}

	int32_t SetMicrophoneVolume(uint32_t volume) override {
		return _inner->SetMicrophoneVolume(volume);
	}

	int32_t MicrophoneVolume(uint32_t *volume) const override {
		return _inner->MicrophoneVolume(volume);
	}

	int32_t MaxMicrophoneVolume(uint32_t *maxVolume) const override {
		return _inner->MaxMicrophoneVolume(maxVolume);
	}

	int32_t MinMicrophoneVolume(uint32_t *minVolume) const override {
		return _inner->MinMicrophoneVolume(minVolume);
	}

	int32_t SpeakerMuteIsAvailable(bool *available) override {
		return _inner->SpeakerMuteIsAvailable(available);
	}

	int32_t SetSpeakerMute(bool enable) override {
		return _inner->SetSpeakerMute(enable);
	}

	int32_t SpeakerMute(bool *enabled) const override {
		return _inner->SpeakerMute(enabled);
	}

	int32_t MicrophoneMuteIsAvailable(bool *available) override {
		return _inner->MicrophoneMuteIsAvailable(available);
	}

	int32_t SetMicrophoneMute(bool enable) override {
		return _inner->SetMicrophoneMute(enable);
	}

	int32_t MicrophoneMute(bool *enabled) const override {
		return _inner->MicrophoneMute(enabled);
	}

	int32_t StereoPlayoutIsAvailable(bool *available) const override {
		return _inner->StereoPlayoutIsAvailable(available);
	}

	int32_t SetStereoPlayout(bool enable) override {
		return _inner->SetStereoPlayout(enable);
	}

	int32_t StereoPlayout(bool *enabled) const override {
		return _inner->StereoPlayout(enabled);
	}

	int32_t StereoRecordingIsAvailable(bool *available) const override {
		return _inner->StereoRecordingIsAvailable(available);
	}

	int32_t SetStereoRecording(bool enable) override {
		_transport.resetPitchShifter();
		return _inner->SetStereoRecording(enable);
	}

	int32_t StereoRecording(bool *enabled) const override {
		return _inner->StereoRecording(enabled);
	}

	int32_t PlayoutDelay(uint16_t *delayMS) const override {
		return _inner->PlayoutDelay(delayMS);
	}

	bool BuiltInAECIsAvailable() const override {
		return false;
	}

	bool BuiltInAGCIsAvailable() const override {
		return false;
	}

	bool BuiltInNSIsAvailable() const override {
		return false;
	}

	int32_t EnableBuiltInAEC(bool) override {
		return -1;
	}

	int32_t EnableBuiltInAGC(bool) override {
		return -1;
	}

	int32_t EnableBuiltInNS(bool) override {
		return -1;
	}

	int32_t GetPlayoutUnderrunCount() const override {
		return _inner->GetPlayoutUnderrunCount();
	}

	absl::optional<Stats> GetStats() const override {
		return _inner->GetStats();
	}

#if defined(WEBRTC_IOS)
	int GetPlayoutAudioParameters(webrtc::AudioParameters *params) const override {
		return _inner->GetPlayoutAudioParameters(params);
	}

	int GetRecordAudioParameters(webrtc::AudioParameters *params) const override {
		return _inner->GetRecordAudioParameters(params);
	}
#endif

private:
	Webrtc::AudioDeviceModulePtr _inner;
	PitchShiftAudioTransport _transport;
};

} // namespace

auto PitchShiftAudioDeviceModuleCreator(
	Fn<void(Fn<void(Webrtc::DeviceResolvedId)>)> saveSetDeviceIdCallback)
-> std::function<Webrtc::AudioDeviceModulePtr(webrtc::TaskQueueFactory*)> {
	return [=](webrtc::TaskQueueFactory *factory) -> Webrtc::AudioDeviceModulePtr {
		auto inner = Webrtc::CreateAudioDeviceModule(
			factory,
			saveSetDeviceIdCallback);
		if (!inner) {
			return nullptr;
		}
		return rtc::make_ref_counted<PitchShiftAudioDeviceModule>(
			std::move(inner));
	};
}

} // namespace FA::Audio
