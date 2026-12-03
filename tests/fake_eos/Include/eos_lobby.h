#pragma once

// Part of the fake EOS SDK (see eos_sdk.h): the Lobby interface, with the names and shapes Epic's
// public documentation gives. Lobbies live in fake_eos::lobbies; the tests add other players'
// lobbies there, make members join, leave and speak, and read back what the glue did.

#include "eos_sdk.h"

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <deque>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <variant>
#include <vector>

#define EOS_LOBBY_CREATELOBBY_API_LATEST 10
#define EOS_LOBBY_UPDATELOBBYMODIFICATION_API_LATEST 1
#define EOS_LOBBY_UPDATELOBBY_API_LATEST 1
#define EOS_LOBBY_CREATELOBBYSEARCH_API_LATEST 1
#define EOS_LOBBY_COPYLOBBYDETAILSHANDLE_API_LATEST 1
#define EOS_LOBBY_JOINLOBBY_API_LATEST 5
#define EOS_LOBBY_JOINLOBBYBYID_API_LATEST 3
#define EOS_LOBBY_LEAVELOBBY_API_LATEST 1
#define EOS_LOBBY_KICKMEMBER_API_LATEST 1
#define EOS_LOBBY_GETRTCROOMNAME_API_LATEST 1
#define EOS_LOBBY_ADDNOTIFYLOBBYUPDATERECEIVED_API_LATEST 1
#define EOS_LOBBY_ADDNOTIFYLOBBYMEMBERUPDATERECEIVED_API_LATEST 1
#define EOS_LOBBY_ADDNOTIFYLOBBYMEMBERSTATUSRECEIVED_API_LATEST 1
#define EOS_LOBBY_ATTRIBUTEDATA_API_LATEST 1
#define EOS_LOBBYMODIFICATION_ADDATTRIBUTE_API_LATEST 2
#define EOS_LOBBYMODIFICATION_REMOVEATTRIBUTE_API_LATEST 1
#define EOS_LOBBYMODIFICATION_ADDMEMBERATTRIBUTE_API_LATEST 2
#define EOS_LOBBYMODIFICATION_REMOVEMEMBERATTRIBUTE_API_LATEST 1
#define EOS_LOBBYSEARCH_SETPARAMETER_API_LATEST 1
#define EOS_LOBBYSEARCH_FIND_API_LATEST 1
#define EOS_LOBBYSEARCH_GETSEARCHRESULTCOUNT_API_LATEST 1
#define EOS_LOBBYSEARCH_COPYSEARCHRESULTBYINDEX_API_LATEST 1
#define EOS_LOBBYDETAILS_COPYINFO_API_LATEST 1
#define EOS_LOBBYDETAILS_GETATTRIBUTECOUNT_API_LATEST 1
#define EOS_LOBBYDETAILS_COPYATTRIBUTEBYINDEX_API_LATEST 1
#define EOS_LOBBYDETAILS_GETMEMBERCOUNT_API_LATEST 1
#define EOS_LOBBYDETAILS_GETMEMBERBYINDEX_API_LATEST 1
#define EOS_LOBBYDETAILS_GETMEMBERATTRIBUTECOUNT_API_LATEST 1
#define EOS_LOBBYDETAILS_COPYMEMBERATTRIBUTEBYINDEX_API_LATEST 1
#define EOS_LOBBY_SEARCH_BUCKET_ID "bucket"

using EOS_LobbyId = const char*;

enum EOS_ELobbyPermissionLevel : std::int32_t {
    EOS_LPL_PUBLICADVERTISED = 0,
    EOS_LPL_JOINVIAPRESENCE = 1,
    EOS_LPL_INVITEONLY = 2,
};
enum EOS_ELobbyAttributeVisibility : std::int32_t { EOS_LAT_PUBLIC = 0, EOS_LAT_PRIVATE = 1 };
enum EOS_EAttributeType : std::int32_t {
    EOS_AT_BOOLEAN = 0,
    EOS_AT_INT64 = 1,
    EOS_AT_DOUBLE = 2,
    EOS_AT_STRING = 3,
};
using EOS_ELobbyAttributeType = EOS_EAttributeType;
enum EOS_EComparisonOp : std::int32_t { EOS_CO_EQUAL = 0, EOS_CO_NOTEQUAL = 1 };
enum EOS_ELobbyMemberStatus : std::int32_t {
    EOS_LMS_JOINED = 0,
    EOS_LMS_LEFT = 1,
    EOS_LMS_DISCONNECTED = 2,
    EOS_LMS_KICKED = 3,
    EOS_LMS_PROMOTED = 4,
    EOS_LMS_CLOSED = 5,
};

struct EOS_LobbyHandle {};
struct EOS_LobbyModificationHandle;
struct EOS_LobbySearchHandle;
struct EOS_LobbyDetailsHandle;
using EOS_HLobby = EOS_LobbyHandle*;
using EOS_HLobbyModification = EOS_LobbyModificationHandle*;
using EOS_HLobbySearch = EOS_LobbySearchHandle*;
using EOS_HLobbyDetails = EOS_LobbyDetailsHandle*;

struct EOS_Lobby_LocalRTCOptions;

struct EOS_Lobby_AttributeData {
    std::int32_t ApiVersion;
    const char* Key;
    union {
        std::int64_t AsInt64;
        double AsDouble;
        EOS_Bool AsBool;
        const char* AsUtf8;
    } Value;
    EOS_ELobbyAttributeType ValueType;
};
struct EOS_Lobby_Attribute {
    std::int32_t ApiVersion;
    EOS_Lobby_AttributeData* Data;
    EOS_ELobbyAttributeVisibility Visibility;
};

struct EOS_Lobby_CreateLobbyOptions {
    std::int32_t ApiVersion;
    EOS_ProductUserId LocalUserId;
    std::uint32_t MaxLobbyMembers;
    EOS_ELobbyPermissionLevel PermissionLevel;
    EOS_Bool bPresenceEnabled;
    EOS_Bool bAllowInvites;
    const char* BucketId;
    EOS_Bool bDisableHostMigration;
    EOS_Bool bEnableRTCRoom;
    const EOS_Lobby_LocalRTCOptions* LocalRTCOptions;
    const char* LobbyId;
    EOS_Bool bEnableJoinById;
    EOS_Bool bRejoinAfterKickRequiresInvite;
    const std::uint32_t* AllowedPlatformIds;
    std::uint32_t AllowedPlatformIdsCount;
    EOS_Bool bCrossplayOptOut;
};
struct EOS_Lobby_CreateLobbyCallbackInfo {
    EOS_EResult ResultCode;
    void* ClientData;
    EOS_LobbyId LobbyId;
};
struct EOS_Lobby_UpdateLobbyModificationOptions {
    std::int32_t ApiVersion;
    EOS_ProductUserId LocalUserId;
    EOS_LobbyId LobbyId;
};
struct EOS_LobbyModification_AddAttributeOptions {
    std::int32_t ApiVersion;
    const EOS_Lobby_AttributeData* Attribute;
    EOS_ELobbyAttributeVisibility Visibility;
};
struct EOS_LobbyModification_RemoveAttributeOptions {
    std::int32_t ApiVersion;
    const char* Key;
};
struct EOS_LobbyModification_AddMemberAttributeOptions {
    std::int32_t ApiVersion;
    const EOS_Lobby_AttributeData* Attribute;
    EOS_ELobbyAttributeVisibility Visibility;
};
struct EOS_LobbyModification_RemoveMemberAttributeOptions {
    std::int32_t ApiVersion;
    const char* Key;
};
struct EOS_Lobby_UpdateLobbyOptions {
    std::int32_t ApiVersion;
    EOS_HLobbyModification LobbyModificationHandle;
};
struct EOS_Lobby_UpdateLobbyCallbackInfo {
    EOS_EResult ResultCode;
    void* ClientData;
    EOS_LobbyId LobbyId;
};
struct EOS_Lobby_CreateLobbySearchOptions {
    std::int32_t ApiVersion;
    std::uint32_t MaxResults;
};
struct EOS_LobbySearch_SetParameterOptions {
    std::int32_t ApiVersion;
    const EOS_Lobby_AttributeData* Parameter;
    EOS_EComparisonOp ComparisonOp;
};
struct EOS_LobbySearch_FindOptions {
    std::int32_t ApiVersion;
    EOS_ProductUserId LocalUserId;
};
struct EOS_LobbySearch_FindCallbackInfo {
    EOS_EResult ResultCode;
    void* ClientData;
};
struct EOS_LobbySearch_GetSearchResultCountOptions {
    std::int32_t ApiVersion;
};
struct EOS_LobbySearch_CopySearchResultByIndexOptions {
    std::int32_t ApiVersion;
    std::uint32_t LobbyIndex;
};
struct EOS_Lobby_CopyLobbyDetailsHandleOptions {
    std::int32_t ApiVersion;
    EOS_LobbyId LobbyId;
    EOS_ProductUserId LocalUserId;
};
struct EOS_LobbyDetails_CopyInfoOptions {
    std::int32_t ApiVersion;
};
struct EOS_LobbyDetails_Info {
    std::int32_t ApiVersion;
    EOS_LobbyId LobbyId;
    EOS_ProductUserId LobbyOwnerUserId;
    EOS_ELobbyPermissionLevel PermissionLevel;
    std::uint32_t AvailableSlots;
    std::uint32_t MaxMembers;
    EOS_Bool bAllowInvites;
    const char* BucketId;
    EOS_Bool bAllowHostMigration;
    EOS_Bool bRTCRoomEnabled;
    EOS_Bool bAllowJoinById;
    EOS_Bool bRejoinAfterKickRequiresInvite;
};
struct EOS_LobbyDetails_GetAttributeCountOptions {
    std::int32_t ApiVersion;
};
struct EOS_LobbyDetails_CopyAttributeByIndexOptions {
    std::int32_t ApiVersion;
    std::uint32_t AttrIndex;
};
struct EOS_LobbyDetails_GetMemberCountOptions {
    std::int32_t ApiVersion;
};
struct EOS_LobbyDetails_GetMemberByIndexOptions {
    std::int32_t ApiVersion;
    std::uint32_t MemberIndex;
};
struct EOS_LobbyDetails_GetMemberAttributeCountOptions {
    std::int32_t ApiVersion;
    EOS_ProductUserId TargetUserId;
};
struct EOS_LobbyDetails_CopyMemberAttributeByIndexOptions {
    std::int32_t ApiVersion;
    EOS_ProductUserId TargetUserId;
    std::uint32_t AttrIndex;
};
struct EOS_Lobby_JoinLobbyOptions {
    std::int32_t ApiVersion;
    EOS_HLobbyDetails LobbyDetailsHandle;
    EOS_ProductUserId LocalUserId;
    EOS_Bool bPresenceEnabled;
    const EOS_Lobby_LocalRTCOptions* LocalRTCOptions;
    EOS_Bool bCrossplayOptOut;
};
struct EOS_Lobby_JoinLobbyCallbackInfo {
    EOS_EResult ResultCode;
    void* ClientData;
    EOS_LobbyId LobbyId;
};
struct EOS_Lobby_JoinLobbyByIdOptions {
    std::int32_t ApiVersion;
    EOS_LobbyId LobbyId;
    EOS_ProductUserId LocalUserId;
    EOS_Bool bPresenceEnabled;
    const EOS_Lobby_LocalRTCOptions* LocalRTCOptions;
    EOS_Bool bCrossplayOptOut;
};
struct EOS_Lobby_JoinLobbyByIdCallbackInfo {
    EOS_EResult ResultCode;
    void* ClientData;
    EOS_LobbyId LobbyId;
};
struct EOS_Lobby_LeaveLobbyOptions {
    std::int32_t ApiVersion;
    EOS_ProductUserId LocalUserId;
    EOS_LobbyId LobbyId;
};
struct EOS_Lobby_LeaveLobbyCallbackInfo {
    EOS_EResult ResultCode;
    void* ClientData;
    EOS_LobbyId LobbyId;
};
struct EOS_Lobby_KickMemberOptions {
    std::int32_t ApiVersion;
    EOS_LobbyId LobbyId;
    EOS_ProductUserId LocalUserId;
    EOS_ProductUserId TargetUserId;
};
struct EOS_Lobby_KickMemberCallbackInfo {
    EOS_EResult ResultCode;
    void* ClientData;
    EOS_LobbyId LobbyId;
};
struct EOS_Lobby_GetRTCRoomNameOptions {
    std::int32_t ApiVersion;
    EOS_LobbyId LobbyId;
    EOS_ProductUserId LocalUserId;
};
struct EOS_Lobby_AddNotifyLobbyUpdateReceivedOptions {
    std::int32_t ApiVersion;
};
struct EOS_Lobby_LobbyUpdateReceivedCallbackInfo {
    void* ClientData;
    EOS_LobbyId LobbyId;
};
struct EOS_Lobby_AddNotifyLobbyMemberUpdateReceivedOptions {
    std::int32_t ApiVersion;
};
struct EOS_Lobby_LobbyMemberUpdateReceivedCallbackInfo {
    void* ClientData;
    EOS_LobbyId LobbyId;
    EOS_ProductUserId TargetUserId;
};
struct EOS_Lobby_AddNotifyLobbyMemberStatusReceivedOptions {
    std::int32_t ApiVersion;
};
struct EOS_Lobby_LobbyMemberStatusReceivedCallbackInfo {
    void* ClientData;
    EOS_LobbyId LobbyId;
    EOS_ProductUserId TargetUserId;
    EOS_ELobbyMemberStatus CurrentStatus;
};

using EOS_Lobby_OnLobbyUpdateReceivedCallback =
    void (*)(const EOS_Lobby_LobbyUpdateReceivedCallbackInfo*);
using EOS_Lobby_OnLobbyMemberUpdateReceivedCallback =
    void (*)(const EOS_Lobby_LobbyMemberUpdateReceivedCallbackInfo*);
using EOS_Lobby_OnLobbyMemberStatusReceivedCallback =
    void (*)(const EOS_Lobby_LobbyMemberStatusReceivedCallbackInfo*);

namespace fake_eos {

using Value = std::variant<bool, std::int64_t, double, std::string>;

struct LobbyMember {
    std::string user; // product user id
    std::map<std::string, Value> attributes;
};

struct Lobby {
    std::string id;
    std::string owner;
    std::string bucket;
    std::uint32_t max_members = 4;
    EOS_ELobbyPermissionLevel permission = EOS_LPL_PUBLICADVERTISED;
    bool rtc = false;
    std::map<std::string, Value> attributes;
    std::vector<LobbyMember> members;
};

// What the fake Lobby interface holds, beside fake_eos::state.
struct Lobbies {
    std::vector<Lobby> lobbies;
    int next = 1;
    std::vector<std::string> calls;  // what the glue asked, in order, as "call detail"
    std::vector<std::string> search; // the last search's parameters, as "key=value"
    std::vector<Lobby> found;        // the last search's results
    std::uint64_t next_notification = 1;
    std::map<std::uint64_t, std::pair<void*, EOS_Lobby_OnLobbyUpdateReceivedCallback>> updates;
    std::map<std::uint64_t, std::pair<void*, EOS_Lobby_OnLobbyMemberUpdateReceivedCallback>>
        member_updates;
    std::map<std::uint64_t, std::pair<void*, EOS_Lobby_OnLobbyMemberStatusReceivedCallback>>
        statuses;
    std::deque<std::string> strings; // kept alive for ids handed out
};

inline Lobbies lobbies;

inline EOS_LobbyHandle lobby_handle;

inline const char* keep(const std::string& text) {
    lobbies.strings.push_back(text);
    return lobbies.strings.back().c_str();
}

inline Lobby* find_lobby(const std::string& id) {
    for (Lobby& lobby : lobbies.lobbies) {
        if (lobby.id == id) {
            return &lobby;
        }
    }
    return nullptr;
}

inline Value value_of(const EOS_Lobby_AttributeData& data) {
    switch (data.ValueType) {
    case EOS_AT_BOOLEAN:
        return data.Value.AsBool == EOS_TRUE;
    case EOS_AT_INT64:
        return data.Value.AsInt64;
    case EOS_AT_DOUBLE:
        return data.Value.AsDouble;
    case EOS_AT_STRING:
        return std::string(data.Value.AsUtf8);
    }
    return false;
}

inline std::string text_of(const Value& value) {
    if (const auto* b = std::get_if<bool>(&value)) {
        return *b ? "true" : "false";
    }
    if (const auto* i = std::get_if<std::int64_t>(&value)) {
        return std::to_string(*i);
    }
    if (const auto* d = std::get_if<double>(&value)) {
        return std::to_string(*d);
    }
    return std::get<std::string>(value);
}

// Tells the glue a lobby changed, at the next tick, as EOS does.
inline void notify_update(const std::string& id) {
    for (const auto& [handle, entry] : lobbies.updates) {
        EOS_Lobby_LobbyUpdateReceivedCallbackInfo info{};
        info.LobbyId = keep(id);
        later(info, entry.first, entry.second);
    }
}

inline void notify_status(const std::string& id, const std::string& user,
                          EOS_ELobbyMemberStatus status) {
    for (const auto& [handle, entry] : lobbies.statuses) {
        EOS_Lobby_LobbyMemberStatusReceivedCallbackInfo info{};
        info.LobbyId = keep(id);
        info.TargetUserId = fake_eos::user(user);
        info.CurrentStatus = status;
        later(info, entry.first, entry.second);
    }
}

// Another player joins or leaves a lobby, as the tests make them.
inline void join(const std::string& id, const std::string& user, const std::string& name) {
    Lobby* lobby = find_lobby(id);
    LobbyMember member;
    member.user = user;
    member.attributes["name"] = name;
    lobby->members.push_back(member);
    notify_status(id, user, EOS_LMS_JOINED);
}

inline void leave(const std::string& id, const std::string& user) {
    Lobby* lobby = find_lobby(id);
    std::erase_if(lobby->members, [&](const LobbyMember& each) { return each.user == user; });
    notify_status(id, user, EOS_LMS_LEFT);
}

// The handles the glue holds.
struct Modification {
    std::string lobby;
    std::string user;
    std::map<std::string, std::optional<Value>> attributes;
    std::map<std::string, std::optional<Value>> member_attributes;
};
struct Search {
    std::uint32_t max = 10;
    std::map<std::string, Value> parameters;
    std::vector<Lobby> results;
};

} // namespace fake_eos

struct EOS_LobbyModificationHandle {
    fake_eos::Modification modification;
};
struct EOS_LobbySearchHandle {
    fake_eos::Search search;
};
struct EOS_LobbyDetailsHandle {
    fake_eos::Lobby lobby;
    std::vector<std::unique_ptr<std::string>> strings;
};

inline EOS_HLobby EOS_Platform_GetLobbyInterface(EOS_HPlatform /*platform*/) {
    return &fake_eos::lobby_handle;
}

template <typename Callback>
void EOS_Lobby_CreateLobby(EOS_HLobby /*lobby*/, const EOS_Lobby_CreateLobbyOptions* options,
                           void* client, Callback callback) {
    auto& lobbies = fake_eos::lobbies;
    if (options->bEnableRTCRoom == EOS_TRUE && !fake_eos::state.rtc) {
        // Voice rooms need a platform made with RTCOptions.
        EOS_Lobby_CreateLobbyCallbackInfo failed{};
        failed.ResultCode = EOS_InvalidParameters;
        fake_eos::later(failed, client, callback);
        return;
    }
    fake_eos::Lobby lobby;
    lobby.id = "eos-lobby-" + std::to_string(lobbies.next++);
    lobby.owner = options->LocalUserId->id;
    lobby.bucket = options->BucketId != nullptr ? options->BucketId : "";
    lobby.max_members = options->MaxLobbyMembers;
    lobby.permission = options->PermissionLevel;
    lobby.rtc = options->bEnableRTCRoom == EOS_TRUE;
    lobby.members.push_back({lobby.owner, {}});
    lobbies.calls.push_back("create " + lobby.bucket + " " + std::to_string(lobby.max_members) +
                            (lobby.rtc ? " rtc" : "") +
                            (options->bEnableJoinById == EOS_TRUE ? " by-id" : ""));
    lobbies.lobbies.push_back(lobby);
    EOS_Lobby_CreateLobbyCallbackInfo info{};
    info.ResultCode = EOS_Success;
    info.LobbyId = fake_eos::keep(lobby.id);
    fake_eos::later(info, client, callback);
}

inline EOS_EResult
EOS_Lobby_UpdateLobbyModification(EOS_HLobby /*lobby*/,
                                  const EOS_Lobby_UpdateLobbyModificationOptions* options,
                                  EOS_HLobbyModification* out) {
    if (fake_eos::find_lobby(options->LobbyId) == nullptr) {
        return EOS_NotFound;
    }
    *out = new EOS_LobbyModificationHandle{{options->LobbyId, options->LocalUserId->id, {}, {}}};
    return EOS_Success;
}

inline EOS_EResult
EOS_LobbyModification_AddAttribute(EOS_HLobbyModification handle,
                                   const EOS_LobbyModification_AddAttributeOptions* options) {
    handle->modification.attributes[options->Attribute->Key] =
        fake_eos::value_of(*options->Attribute);
    return EOS_Success;
}

inline EOS_EResult
EOS_LobbyModification_RemoveAttribute(EOS_HLobbyModification handle,
                                      const EOS_LobbyModification_RemoveAttributeOptions* options) {
    handle->modification.attributes[options->Key] = std::nullopt;
    return EOS_Success;
}

inline EOS_EResult EOS_LobbyModification_AddMemberAttribute(
    EOS_HLobbyModification handle, const EOS_LobbyModification_AddMemberAttributeOptions* options) {
    handle->modification.member_attributes[options->Attribute->Key] =
        fake_eos::value_of(*options->Attribute);
    return EOS_Success;
}

inline EOS_EResult EOS_LobbyModification_RemoveMemberAttribute(
    EOS_HLobbyModification handle,
    const EOS_LobbyModification_RemoveMemberAttributeOptions* options) {
    handle->modification.member_attributes[options->Key] = std::nullopt;
    return EOS_Success;
}

inline void EOS_LobbyModification_Release(EOS_HLobbyModification handle) {
    delete handle;
}

template <typename Callback>
void EOS_Lobby_UpdateLobby(EOS_HLobby /*lobby*/, const EOS_Lobby_UpdateLobbyOptions* options,
                           void* client, Callback callback) {
    const fake_eos::Modification& change = options->LobbyModificationHandle->modification;
    fake_eos::Lobby* lobby = fake_eos::find_lobby(change.lobby);
    EOS_Lobby_UpdateLobbyCallbackInfo info{};
    info.LobbyId = fake_eos::keep(change.lobby);
    info.ResultCode = EOS_Success;
    if (!change.attributes.empty() && lobby->owner != change.user) {
        info.ResultCode = EOS_Lobby_NotOwner; // only the owner changes the lobby's attributes
    } else {
        for (const auto& [key, value] : change.attributes) {
            fake_eos::lobbies.calls.push_back("set " + key + "=" +
                                              (value ? fake_eos::text_of(*value) : "-"));
            if (value) {
                lobby->attributes[key] = *value;
            } else {
                lobby->attributes.erase(key);
            }
        }
        for (fake_eos::LobbyMember& member : lobby->members) {
            if (member.user != change.user) {
                continue;
            }
            for (const auto& [key, value] : change.member_attributes) {
                fake_eos::lobbies.calls.push_back("member " + key + "=" +
                                                  (value ? fake_eos::text_of(*value) : "-"));
                if (value) {
                    member.attributes[key] = *value;
                } else {
                    member.attributes.erase(key);
                }
            }
        }
    }
    fake_eos::later(info, client, callback);
}

inline EOS_EResult EOS_Lobby_CreateLobbySearch(EOS_HLobby /*lobby*/,
                                               const EOS_Lobby_CreateLobbySearchOptions* options,
                                               EOS_HLobbySearch* out) {
    *out = new EOS_LobbySearchHandle{};
    (*out)->search.max = options->MaxResults;
    return EOS_Success;
}

inline EOS_EResult
EOS_LobbySearch_SetParameter(EOS_HLobbySearch search,
                             const EOS_LobbySearch_SetParameterOptions* options) {
    if (options->ComparisonOp != EOS_CO_EQUAL) {
        return EOS_InvalidCredentials;
    }
    search->search.parameters[options->Parameter->Key] = fake_eos::value_of(*options->Parameter);
    return EOS_Success;
}

template <typename Callback>
void EOS_LobbySearch_Find(EOS_HLobbySearch search, const EOS_LobbySearch_FindOptions* /*options*/,
                          void* client, Callback callback) {
    auto& lobbies = fake_eos::lobbies;
    lobbies.search.clear();
    for (const auto& [key, value] : search->search.parameters) {
        lobbies.search.push_back(key + "=" + fake_eos::text_of(value));
    }
    search->search.results.clear();
    for (const fake_eos::Lobby& lobby : lobbies.lobbies) {
        if (lobby.permission != EOS_LPL_PUBLICADVERTISED ||
            search->search.results.size() >= search->search.max) {
            continue;
        }
        bool matches = true;
        for (const auto& [key, value] : search->search.parameters) {
            if (key == EOS_LOBBY_SEARCH_BUCKET_ID) {
                matches = matches && std::get<std::string>(value) == lobby.bucket;
            } else {
                const auto it = lobby.attributes.find(key);
                matches = matches && it != lobby.attributes.end() && it->second == value;
            }
        }
        if (matches) {
            search->search.results.push_back(lobby);
        }
    }
    EOS_LobbySearch_FindCallbackInfo info{};
    info.ResultCode = EOS_Success;
    fake_eos::later(info, client, callback);
}

inline std::uint32_t
EOS_LobbySearch_GetSearchResultCount(EOS_HLobbySearch search,
                                     const EOS_LobbySearch_GetSearchResultCountOptions* /*opts*/) {
    return static_cast<std::uint32_t>(search->search.results.size());
}

inline EOS_EResult EOS_LobbySearch_CopySearchResultByIndex(
    EOS_HLobbySearch search, const EOS_LobbySearch_CopySearchResultByIndexOptions* options,
    EOS_HLobbyDetails* out) {
    if (options->LobbyIndex >= search->search.results.size()) {
        return EOS_NotFound;
    }
    *out = new EOS_LobbyDetailsHandle{search->search.results[options->LobbyIndex], {}};
    return EOS_Success;
}

inline void EOS_LobbySearch_Release(EOS_HLobbySearch search) {
    delete search;
}

inline EOS_EResult
EOS_Lobby_CopyLobbyDetailsHandle(EOS_HLobby /*lobby*/,
                                 const EOS_Lobby_CopyLobbyDetailsHandleOptions* options,
                                 EOS_HLobbyDetails* out) {
    const fake_eos::Lobby* lobby = fake_eos::find_lobby(options->LobbyId);
    if (lobby == nullptr) {
        return EOS_NotFound;
    }
    *out = new EOS_LobbyDetailsHandle{*lobby, {}};
    return EOS_Success;
}

inline EOS_EResult EOS_LobbyDetails_CopyInfo(EOS_HLobbyDetails details,
                                             const EOS_LobbyDetails_CopyInfoOptions* /*options*/,
                                             EOS_LobbyDetails_Info** out) {
    const fake_eos::Lobby& lobby = details->lobby;
    auto* info = new EOS_LobbyDetails_Info{};
    info->LobbyId = fake_eos::keep(lobby.id);
    info->LobbyOwnerUserId = fake_eos::user(lobby.owner);
    info->PermissionLevel = lobby.permission;
    info->MaxMembers = lobby.max_members;
    info->AvailableSlots = lobby.max_members - static_cast<std::uint32_t>(lobby.members.size());
    info->BucketId = fake_eos::keep(lobby.bucket);
    info->bRTCRoomEnabled = lobby.rtc ? EOS_TRUE : EOS_FALSE;
    *out = info;
    return EOS_Success;
}

inline void EOS_LobbyDetails_Info_Release(EOS_LobbyDetails_Info* info) {
    delete info;
}

namespace fake_eos {

inline EOS_Lobby_Attribute* copy_attribute(const std::string& key, const Value& value) {
    auto* data = new EOS_Lobby_AttributeData{};
    data->Key = keep(key);
    if (const auto* b = std::get_if<bool>(&value)) {
        data->ValueType = EOS_AT_BOOLEAN;
        data->Value.AsBool = *b ? EOS_TRUE : EOS_FALSE;
    } else if (const auto* i = std::get_if<std::int64_t>(&value)) {
        data->ValueType = EOS_AT_INT64;
        data->Value.AsInt64 = *i;
    } else if (const auto* d = std::get_if<double>(&value)) {
        data->ValueType = EOS_AT_DOUBLE;
        data->Value.AsDouble = *d;
    } else {
        data->ValueType = EOS_AT_STRING;
        data->Value.AsUtf8 = keep(std::get<std::string>(value));
    }
    return new EOS_Lobby_Attribute{1, data, EOS_LAT_PUBLIC};
}

inline const LobbyMember* member_of(const Lobby& lobby, EOS_ProductUserId user) {
    for (const LobbyMember& member : lobby.members) {
        if (user != nullptr && member.user == user->id) {
            return &member;
        }
    }
    return nullptr;
}

} // namespace fake_eos

inline std::uint32_t
EOS_LobbyDetails_GetAttributeCount(EOS_HLobbyDetails details,
                                   const EOS_LobbyDetails_GetAttributeCountOptions* /*options*/) {
    return static_cast<std::uint32_t>(details->lobby.attributes.size());
}

inline EOS_EResult
EOS_LobbyDetails_CopyAttributeByIndex(EOS_HLobbyDetails details,
                                      const EOS_LobbyDetails_CopyAttributeByIndexOptions* options,
                                      EOS_Lobby_Attribute** out) {
    if (options->AttrIndex >= details->lobby.attributes.size()) {
        return EOS_NotFound;
    }
    auto it = details->lobby.attributes.begin();
    std::advance(it, options->AttrIndex);
    *out = fake_eos::copy_attribute(it->first, it->second);
    return EOS_Success;
}

inline void EOS_Lobby_Attribute_Release(EOS_Lobby_Attribute* attribute) {
    delete attribute->Data;
    delete attribute;
}

inline std::uint32_t
EOS_LobbyDetails_GetMemberCount(EOS_HLobbyDetails details,
                                const EOS_LobbyDetails_GetMemberCountOptions* /*options*/) {
    return static_cast<std::uint32_t>(details->lobby.members.size());
}

inline EOS_ProductUserId
EOS_LobbyDetails_GetMemberByIndex(EOS_HLobbyDetails details,
                                  const EOS_LobbyDetails_GetMemberByIndexOptions* options) {
    if (options->MemberIndex >= details->lobby.members.size()) {
        return nullptr;
    }
    return fake_eos::user(details->lobby.members[options->MemberIndex].user);
}

inline std::uint32_t EOS_LobbyDetails_GetMemberAttributeCount(
    EOS_HLobbyDetails details, const EOS_LobbyDetails_GetMemberAttributeCountOptions* options) {
    const fake_eos::LobbyMember* member =
        fake_eos::member_of(details->lobby, options->TargetUserId);
    return member != nullptr ? static_cast<std::uint32_t>(member->attributes.size()) : 0;
}

inline EOS_EResult EOS_LobbyDetails_CopyMemberAttributeByIndex(
    EOS_HLobbyDetails details, const EOS_LobbyDetails_CopyMemberAttributeByIndexOptions* options,
    EOS_Lobby_Attribute** out) {
    const fake_eos::LobbyMember* member =
        fake_eos::member_of(details->lobby, options->TargetUserId);
    if (member == nullptr || options->AttrIndex >= member->attributes.size()) {
        return EOS_NotFound;
    }
    auto it = member->attributes.begin();
    std::advance(it, options->AttrIndex);
    *out = fake_eos::copy_attribute(it->first, it->second);
    return EOS_Success;
}

inline void EOS_LobbyDetails_Release(EOS_HLobbyDetails details) {
    delete details;
}

namespace fake_eos {

template <typename Info, typename Callback>
void join_lobby(const std::string& id, EOS_ProductUserId user, void* client, Callback callback) {
    Info info{};
    info.LobbyId = keep(id);
    Lobby* lobby = find_lobby(id);
    lobbies.calls.push_back("join " + id);
    if (lobby == nullptr) {
        info.ResultCode = EOS_NotFound;
    } else if (lobby->members.size() >= lobby->max_members) {
        info.ResultCode = EOS_Lobby_TooManyPlayers;
    } else {
        info.ResultCode = EOS_Success;
        if (member_of(*lobby, user) == nullptr) {
            lobby->members.push_back({user->id, {}});
        }
    }
    later(info, client, callback);
}

} // namespace fake_eos

template <typename Callback>
void EOS_Lobby_JoinLobby(EOS_HLobby /*lobby*/, const EOS_Lobby_JoinLobbyOptions* options,
                         void* client, Callback callback) {
    fake_eos::join_lobby<EOS_Lobby_JoinLobbyCallbackInfo>(options->LobbyDetailsHandle->lobby.id,
                                                          options->LocalUserId, client, callback);
}

template <typename Callback>
void EOS_Lobby_JoinLobbyById(EOS_HLobby /*lobby*/, const EOS_Lobby_JoinLobbyByIdOptions* options,
                             void* client, Callback callback) {
    fake_eos::join_lobby<EOS_Lobby_JoinLobbyByIdCallbackInfo>(
        options->LobbyId, options->LocalUserId, client, callback);
}

template <typename Callback>
void EOS_Lobby_LeaveLobby(EOS_HLobby /*lobby*/, const EOS_Lobby_LeaveLobbyOptions* options,
                          void* client, Callback callback) {
    EOS_Lobby_LeaveLobbyCallbackInfo info{};
    info.LobbyId = fake_eos::keep(options->LobbyId);
    info.ResultCode = EOS_Success;
    fake_eos::lobbies.calls.push_back(std::string("leave ") + options->LobbyId);
    if (fake_eos::Lobby* lobby = fake_eos::find_lobby(options->LobbyId); lobby != nullptr) {
        const std::string user = options->LocalUserId->id;
        std::erase_if(lobby->members,
                      [&](const fake_eos::LobbyMember& each) { return each.user == user; });
        if (lobby->owner == user) {
            // The owner leaving with no host migration closes it.
            const std::string id = lobby->id;
            std::erase_if(fake_eos::lobbies.lobbies,
                          [&](const fake_eos::Lobby& each) { return each.id == id; });
        }
    }
    fake_eos::later(info, client, callback);
}

template <typename Callback>
void EOS_Lobby_KickMember(EOS_HLobby /*lobby*/, const EOS_Lobby_KickMemberOptions* options,
                          void* client, Callback callback) {
    EOS_Lobby_KickMemberCallbackInfo info{};
    info.LobbyId = fake_eos::keep(options->LobbyId);
    fake_eos::Lobby* lobby = fake_eos::find_lobby(options->LobbyId);
    info.ResultCode = lobby != nullptr && lobby->owner == options->LocalUserId->id
                          ? EOS_Success
                          : EOS_Lobby_NotOwner;
    if (info.ResultCode == EOS_Success) {
        const std::string target = options->TargetUserId->id;
        fake_eos::lobbies.calls.push_back("kick " + target);
        std::erase_if(lobby->members,
                      [&](const fake_eos::LobbyMember& each) { return each.user == target; });
        fake_eos::notify_status(lobby->id, target, EOS_LMS_KICKED);
    }
    fake_eos::later(info, client, callback);
}

inline EOS_EResult EOS_Lobby_GetRTCRoomName(EOS_HLobby /*lobby*/,
                                            const EOS_Lobby_GetRTCRoomNameOptions* options,
                                            char* out, std::uint32_t* size) {
    const fake_eos::Lobby* lobby = fake_eos::find_lobby(options->LobbyId);
    if (lobby == nullptr || !lobby->rtc) {
        return EOS_NotFound;
    }
    const std::string room = "room-" + lobby->id;
    if (room.size() + 1 > *size) {
        *size = static_cast<std::uint32_t>(room.size() + 1);
        return EOS_InvalidCredentials;
    }
    std::memcpy(out, room.c_str(), room.size() + 1);
    *size = static_cast<std::uint32_t>(room.size() + 1);
    return EOS_Success;
}

inline std::uint64_t
EOS_Lobby_AddNotifyLobbyUpdateReceived(EOS_HLobby /*lobby*/,
                                       const EOS_Lobby_AddNotifyLobbyUpdateReceivedOptions* /*o*/,
                                       void* client, EOS_Lobby_OnLobbyUpdateReceivedCallback call) {
    const std::uint64_t id = fake_eos::lobbies.next_notification++;
    fake_eos::lobbies.updates[id] = {client, call};
    return id;
}
inline void EOS_Lobby_RemoveNotifyLobbyUpdateReceived(EOS_HLobby /*lobby*/, std::uint64_t id) {
    fake_eos::lobbies.updates.erase(id);
}
inline std::uint64_t EOS_Lobby_AddNotifyLobbyMemberUpdateReceived(
    EOS_HLobby /*lobby*/, const EOS_Lobby_AddNotifyLobbyMemberUpdateReceivedOptions* /*o*/,
    void* client, EOS_Lobby_OnLobbyMemberUpdateReceivedCallback call) {
    const std::uint64_t id = fake_eos::lobbies.next_notification++;
    fake_eos::lobbies.member_updates[id] = {client, call};
    return id;
}
inline void EOS_Lobby_RemoveNotifyLobbyMemberUpdateReceived(EOS_HLobby /*lobby*/,
                                                            std::uint64_t id) {
    fake_eos::lobbies.member_updates.erase(id);
}
inline std::uint64_t EOS_Lobby_AddNotifyLobbyMemberStatusReceived(
    EOS_HLobby /*lobby*/, const EOS_Lobby_AddNotifyLobbyMemberStatusReceivedOptions* /*o*/,
    void* client, EOS_Lobby_OnLobbyMemberStatusReceivedCallback call) {
    const std::uint64_t id = fake_eos::lobbies.next_notification++;
    fake_eos::lobbies.statuses[id] = {client, call};
    return id;
}
inline void EOS_Lobby_RemoveNotifyLobbyMemberStatusReceived(EOS_HLobby /*lobby*/,
                                                            std::uint64_t id) {
    fake_eos::lobbies.statuses.erase(id);
}
