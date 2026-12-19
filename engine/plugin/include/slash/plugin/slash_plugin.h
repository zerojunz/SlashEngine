// Parts of this file are ported from Godot Engine (MIT); see THIRD_PARTY.md.
#ifndef SLASH_PLUGIN_H
#define SLASH_PLUGIN_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* This file is C, which clang-tidy's C++ checks would turn into C++. NOLINTBEGIN */

#define SLASH_PLUGIN_ABI_VERSION 1

#if defined(_WIN32)
#define SLASH_PLUGIN_EXPORT __declspec(dllexport)
#else
#define SLASH_PLUGIN_EXPORT __attribute__((visibility("default")))
#endif

#if defined(__cplusplus)
#define SLASH_ALIGNOF(type) alignof(type)
#elif defined(__STDC_VERSION__) && __STDC_VERSION__ >= 201112L
#define SLASH_ALIGNOF(type) _Alignof(type)
#elif defined(_MSC_VER)
#define SLASH_ALIGNOF(type) __alignof(type)
#else
#define SLASH_ALIGNOF(type) __alignof__(type)
#endif

typedef struct SlashWorld SlashWorld;
typedef struct SlashPlugin SlashPlugin;

typedef uint32_t SlashEntity;
#define SLASH_NO_ENTITY 0xFFFFFFFFu

typedef uint32_t SlashComponent;

typedef void (*SlashProc)(void);
typedef SlashProc (*SlashGetProc)(const char* name);

typedef struct SlashPluginInit {
    uint32_t abi_version;
    void* userdata;
    void (*deinitialize)(void* userdata);
} SlashPluginInit;

typedef int (*SlashPluginEntry)(SlashGetProc get_proc, SlashPlugin* plugin, SlashPluginInit* init);

typedef enum SlashFieldType {
    SLASH_FIELD_BOOL = 1,
    SLASH_FIELD_INT32 = 2,  /* int32_t */
    SLASH_FIELD_INT64 = 3,  /* int64_t */
    SLASH_FIELD_FLOAT = 4,  /* float */
    SLASH_FIELD_DOUBLE = 5, /* double */
    SLASH_FIELD_VEC2 = 6,
    SLASH_FIELD_VEC3 = 7,
    SLASH_FIELD_VEC4 = 8,
    SLASH_FIELD_STRING = 9,
    SLASH_FIELD_ENTITY = 10
} SlashFieldType;

typedef struct SlashField {
    const char* name;
    uint32_t type;
    uint32_t offset;
    uint32_t size;
    const char* doc;
    uint32_t has_min;
    uint32_t has_max;
    double min;
    double max;
} SlashField;

typedef struct SlashComponentInfo {
    const char* name;
    const char* doc;
    uint32_t size;
    uint32_t align;
    const void* defaults;
    const SlashField* fields;
    uint32_t field_count;
} SlashComponentInfo;

typedef struct SlashSystemInfo {
    const char* name;
    const char* doc;
    int32_t priority;
    void (*run)(void* userdata, SlashWorld* world, double tick_seconds);
    void* userdata;
} SlashSystemInfo;

#define SLASH_LOG_DEBUG 0
#define SLASH_LOG_INFO 1
#define SLASH_LOG_WARN 2
#define SLASH_LOG_ERROR 3


typedef const char* (*SlashEngineVersion)(void);
typedef void (*SlashLog)(int level, const char* message, const char* fields_json);

typedef SlashComponent (*SlashRegisterComponent)(SlashPlugin* plugin,
                                                 const SlashComponentInfo* info);
typedef int (*SlashRegisterSystem)(SlashPlugin* plugin, const SlashSystemInfo* info);

typedef SlashComponent (*SlashComponentFind)(SlashWorld* world, const char* name);
typedef void* (*SlashComponentGet)(SlashWorld* world, SlashEntity entity, SlashComponent component);
typedef void* (*SlashComponentAdd)(SlashWorld* world, SlashEntity entity, SlashComponent component);
typedef int (*SlashComponentRemove)(SlashWorld* world, SlashEntity entity,
                                    SlashComponent component);
typedef int64_t (*SlashComponentGetJson)(SlashWorld* world, SlashEntity entity, const char* name,
                                         char* buffer, size_t capacity);
typedef int (*SlashComponentSetJson)(SlashWorld* world, SlashEntity entity, const char* name,
                                     const char* json, char* error, size_t error_capacity);

typedef SlashEntity (*SlashEntityCreate)(SlashWorld* world, const char* id);
typedef void (*SlashEntityDestroy)(SlashWorld* world, SlashEntity entity);
typedef SlashEntity (*SlashEntityFind)(SlashWorld* world, const char* id);
typedef int (*SlashEntityValid)(SlashWorld* world, SlashEntity entity);
typedef int64_t (*SlashEntityId)(SlashWorld* world, SlashEntity entity, char* buffer,
                                 size_t capacity);

typedef void (*SlashWorldEach)(SlashWorld* world, const SlashComponent* components, uint32_t count,
                               void (*visit)(void* userdata, SlashEntity entity, void** components),
                               void* userdata);
typedef void (*SlashWorldEmit)(SlashWorld* world, const char* kind, SlashEntity about,
                               const char* data_json);
typedef void (*SlashWorldEvents)(SlashWorld* world,
                                 void (*visit)(void* userdata, const char* kind, SlashEntity about,
                                               const char* data_json),
                                 void* userdata);
typedef uint64_t (*SlashWorldTick)(SlashWorld* world);

typedef int (*SlashInputPressed)(SlashWorld* world, const char* action);
typedef int (*SlashInputJustPressed)(SlashWorld* world, const char* action);
typedef float (*SlashInputStrength)(SlashWorld* world, const char* action);

/* NOLINTEND */

#ifdef __cplusplus
}
#endif

#endif /* SLASH_PLUGIN_H */
