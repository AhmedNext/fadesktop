/*
This file is part of FAgram Desktop,
the unofficial desktop client based on Telegram Desktop.

For license and copyright information please follow this link:
https://github.com/fagramdesktop/fadesktop/blob/dev/LEGAL
*/
#pragma once

#include "webrtc/webrtc_create_adm.h"

#include <functional>

namespace FA::Audio {

[[nodiscard]] auto PitchShiftAudioDeviceModuleCreator(
	Fn<void(Fn<void(Webrtc::DeviceResolvedId)>)> saveSetDeviceIdCallback)
-> std::function<Webrtc::AudioDeviceModulePtr(webrtc::TaskQueueFactory*)>;

} // namespace FA::Audio
