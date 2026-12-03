#pragma once

// Part of the fake EOS SDK (see eos_sdk.h): the RTC audio interface of a lobby's voice room. The
// tests make members speak with fake_eos::speak and read back the mutes the glue asked for.

#include "eos_rtc.h"
#include "eos_sdk.h"

#include <cstdint>
#include <deque>
#include <map>
#include <string>
#include <tuple>
#include <vector>

#define EOS_RTCAUDIO_UPDATESENDING_API_LATEST 1
#define EOS_RTCAUDIO_UPDATERECEIVING_API_LATEST 1
#define EOS_RTCAUDIO_ADDNOTIFYPARTICIPANTUPDATED_API_LATEST 1

enum EOS_ERTCAudioStatus : std::int32_t {
    EOS_RTCAS_Unsupported = 0,
    EOS_RTCAS_Enabled = 1,
    EOS_RTCAS_Disabled = 2,
    EOS_RTCAS_AdminDisabled = 3,
    EOS_RTCAS_NotListeningDisabled = 4,
};

struct EOS_RTCAudio_UpdateSendingOptions {
    std::int32_t ApiVersion;
    EOS_ProductUserId LocalUserId;
    const char* RoomName;
    EOS_ERTCAudioStatus AudioStatus;
};
struct EOS_RTCAudio_UpdateSendingCallbackInfo {
    EOS_EResult ResultCode;
    void* ClientData;
    EOS_ProductUserId LocalUserId;
    const char* RoomName;
    EOS_ERTCAudioStatus AudioStatus;
};
struct EOS_RTCAudio_UpdateReceivingOptions {
    std::int32_t ApiVersion;
    EOS_ProductUserId LocalUserId;
    const char* RoomName;
    EOS_ProductUserId ParticipantId;
    EOS_Bool bAudioEnabled;
};
struct EOS_RTCAudio_UpdateReceivingCallbackInfo {
    EOS_EResult ResultCode;
    void* ClientData;
    EOS_ProductUserId LocalUserId;
    const char* RoomName;
    EOS_ProductUserId ParticipantId;
    EOS_Bool bAudioEnabled;
};
struct EOS_RTCAudio_AddNotifyParticipantUpdatedOptions {
    std::int32_t ApiVersion;
    EOS_ProductUserId LocalUserId;
    const char* RoomName;
};
struct EOS_RTCAudio_ParticipantUpdatedCallbackInfo {
    void* ClientData;
    EOS_ProductUserId LocalUserId;
    const char* RoomName;
    EOS_ProductUserId ParticipantId;
    EOS_Bool bSpeaking;
    EOS_ERTCAudioStatus AudioStatus;
};
using EOS_RTCAudio_OnParticipantUpdatedCallback =
    void (*)(const EOS_RTCAudio_ParticipantUpdatedCallbackInfo*);

namespace fake_eos {

// What the fake RTC audio interface holds, beside fake_eos::state.
struct Voice {
    std::vector<std::string>
        calls; // "send <room> enabled|disabled", "receive <room> <user> on|off"
    std::uint64_t next_notification = 1;
    std::map<std::uint64_t,
             std::tuple<std::string, void*, EOS_RTCAudio_OnParticipantUpdatedCallback>>
        participants; // by notification id: room, client data, callback
    std::deque<std::string> strings;
};

inline Voice voice;

// A member starts or stops speaking in a room, as the tests make them; the glue hears it at the
// next tick.
inline void speak(const std::string& room, const std::string& user, bool speaking) {
    for (const auto& [id, entry] : voice.participants) {
        if (std::get<0>(entry) != room) {
            continue;
        }
        voice.strings.push_back(room);
        EOS_RTCAudio_ParticipantUpdatedCallbackInfo info{};
        info.RoomName = voice.strings.back().c_str();
        info.ParticipantId = fake_eos::user(user);
        info.bSpeaking = speaking ? EOS_TRUE : EOS_FALSE;
        info.AudioStatus = EOS_RTCAS_Enabled;
        later(info, std::get<1>(entry), std::get<2>(entry));
    }
}

} // namespace fake_eos

template <typename Callback>
void EOS_RTCAudio_UpdateSending(EOS_HRTCAudio /*audio*/,
                                const EOS_RTCAudio_UpdateSendingOptions* options, void* client,
                                Callback callback) {
    fake_eos::voice.calls.push_back(
        std::string("send ") + options->RoomName + " " +
        (options->AudioStatus == EOS_RTCAS_Enabled ? "enabled" : "disabled"));
    EOS_RTCAudio_UpdateSendingCallbackInfo info{};
    info.ResultCode = EOS_Success;
    info.LocalUserId = options->LocalUserId;
    info.AudioStatus = options->AudioStatus;
    fake_eos::later(info, client, callback);
}

template <typename Callback>
void EOS_RTCAudio_UpdateReceiving(EOS_HRTCAudio /*audio*/,
                                  const EOS_RTCAudio_UpdateReceivingOptions* options, void* client,
                                  Callback callback) {
    fake_eos::voice.calls.push_back(std::string("receive ") + options->RoomName + " " +
                                    options->ParticipantId->id + " " +
                                    (options->bAudioEnabled == EOS_TRUE ? "on" : "off"));
    EOS_RTCAudio_UpdateReceivingCallbackInfo info{};
    info.ResultCode = EOS_Success;
    info.LocalUserId = options->LocalUserId;
    info.ParticipantId = options->ParticipantId;
    info.bAudioEnabled = options->bAudioEnabled;
    fake_eos::later(info, client, callback);
}

inline std::uint64_t EOS_RTCAudio_AddNotifyParticipantUpdated(
    EOS_HRTCAudio /*audio*/, const EOS_RTCAudio_AddNotifyParticipantUpdatedOptions* o, void* client,
    EOS_RTCAudio_OnParticipantUpdatedCallback callback) {
    const std::uint64_t id = fake_eos::voice.next_notification++;
    fake_eos::voice.participants[id] = {o->RoomName, client, callback};
    return id;
}

inline void EOS_RTCAudio_RemoveNotifyParticipantUpdated(EOS_HRTCAudio /*audio*/, std::uint64_t id) {
    fake_eos::voice.participants.erase(id);
}
