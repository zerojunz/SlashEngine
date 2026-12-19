#pragma once


#include "eos_sdk.h"

struct EOS_RTCHandle {};
struct EOS_RTCAudioHandle {};
using EOS_HRTC = EOS_RTCHandle*;
using EOS_HRTCAudio = EOS_RTCAudioHandle*;

namespace fake_eos {
inline EOS_RTCHandle rtc_handle;
inline EOS_RTCAudioHandle rtc_audio_handle;
}

inline EOS_HRTC EOS_Platform_GetRTCInterface(EOS_HPlatform /*platform*/) {
    return fake_eos::state.rtc ? &fake_eos::rtc_handle : nullptr;
}

inline EOS_HRTCAudio EOS_RTC_GetAudioInterface(EOS_HRTC rtc) {
    return rtc != nullptr ? &fake_eos::rtc_audio_handle : nullptr;
}
