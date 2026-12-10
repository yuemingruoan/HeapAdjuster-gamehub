/*
 * GameHub Standard Native Mod Runtime ABI (v1)
 *
 * Every native GameHub Mod plugin (*.ghmod.dll) MUST link/integrate ONLY
 * against this standard header and export `gh_mod_init` / `gh_mod_shutdown`.
 * GameHub Loaders MUST NOT expose third-party loader ABIs (e.g., ScriptHookV,
 * ASI DllMain auto-load, ReShade, ENB).
 */

#ifndef GAMEHUB_MOD_API_H
#define GAMEHUB_MOD_API_H

#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

#define GH_MOD_API_VERSION 1u

#if defined(_WIN32)
#  define GH_CALL __cdecl
#  define GH_EXPORT __declspec(dllexport)
#else
#  define GH_CALL
#  define GH_EXPORT __attribute__((visibility("default")))
#endif

typedef enum GhLogLevel {
    GH_LOG_TRACE = 0,
    GH_LOG_DEBUG = 1,
    GH_LOG_INFO  = 2,
    GH_LOG_WARN  = 3,
    GH_LOG_ERROR = 4
} GhLogLevel;

typedef struct GhModInfo {
    uint32_t struct_size;
    const char* package_id;
    const char* mod_dir;       /* UTF-8 absolute path to mod overlay/install dir */
    const char* userdata_dir;  /* UTF-8 absolute path to persistent writable dir */
    void* module_handle;       /* OS HMODULE of this plugin */
    int32_t load_order;
} GhModInfo;

typedef struct GhHostApi {
    uint32_t api_version;      /* GH_MOD_API_VERSION */
    uint32_t struct_size;
    const char* (GH_CALL *get_game_id)(void);
    const char* (GH_CALL *get_game_version)(void);
    void (GH_CALL *log)(int32_t level, const char* tag, const char* message);
    const void* (GH_CALL *query_service)(const char* service_id, uint32_t min_version);
} GhHostApi;

/* ============================================================================
 * Standard Service: "gamehub.script_fiber" (v1)
 * Cooperative fiber scripting + native engine invocation (e.g. GTA V Legacy)
 * ============================================================================ */
#define GH_SERVICE_SCRIPT_FIBER "gamehub.script_fiber"
#define GH_SERVICE_SCRIPT_FIBER_VERSION 1u

typedef void (GH_CALL *GhScriptEntryFn)(void);

typedef struct GhScriptFiberService {
    uint32_t version;
    uint32_t struct_size;
    void (GH_CALL *register_script)(void* mod_handle, GhScriptEntryFn entry);
    void (GH_CALL *register_additional_script)(void* mod_handle, GhScriptEntryFn entry);
    void (GH_CALL *unregister_script)(void* mod_handle);
    void (GH_CALL *unregister_script_fn)(GhScriptEntryFn entry);
    void (GH_CALL *wait_ms)(uint32_t duration_ms);
    void (GH_CALL *native_begin)(uint64_t hash);
    void (GH_CALL *native_push_u64)(uint64_t value);
    uint64_t* (GH_CALL *native_call)(void);
    uint64_t* (GH_CALL *get_global_ptr)(int32_t global_id);
    int32_t (GH_CALL *world_get_vehicles)(int32_t* out_arr, int32_t max_count);
    int32_t (GH_CALL *world_get_peds)(int32_t* out_arr, int32_t max_count);
    int32_t (GH_CALL *world_get_objects)(int32_t* out_arr, int32_t max_count);
    int32_t (GH_CALL *world_get_pickups)(int32_t* out_arr, int32_t max_count);
    uint8_t* (GH_CALL *get_entity_base_address)(int32_t entity_handle);
    int32_t (GH_CALL *get_game_build)(void);
} GhScriptFiberService;

/* ============================================================================
 * Standard Service: "gamehub.input" (v1)
 * Window keyboard/input callback registration
 * ============================================================================ */
#define GH_SERVICE_INPUT "gamehub.input"
#define GH_SERVICE_INPUT_VERSION 1u

typedef void (GH_CALL *GhKeyCallbackFn)(
    uint32_t key,
    uint16_t repeats,
    uint8_t scan_code,
    int32_t is_extended,
    int32_t is_with_alt,
    int32_t was_down_before,
    int32_t is_up_now
);

typedef struct GhInputService {
    uint32_t version;
    uint32_t struct_size;
    void (GH_CALL *register_key_callback)(GhKeyCallbackFn cb);
    void (GH_CALL *unregister_key_callback)(GhKeyCallbackFn cb);
} GhInputService;

/* ============================================================================
 * Standard Service: "gamehub.render" (v1)
 * Present callback and 2D texture overlay primitives
 * ============================================================================ */
#define GH_SERVICE_RENDER "gamehub.render"
#define GH_SERVICE_RENDER_VERSION 1u

typedef void (GH_CALL *GhPresentCallbackFn)(void* swapchain_or_device);

typedef struct GhRenderService {
    uint32_t version;
    uint32_t struct_size;
    void (GH_CALL *register_present_callback)(GhPresentCallbackFn cb);
    void (GH_CALL *unregister_present_callback)(GhPresentCallbackFn cb);
    int32_t (GH_CALL *create_texture)(const char* file_path);
    void (GH_CALL *draw_texture)(
        int32_t id,
        int32_t index,
        int32_t level,
        int32_t time_ms,
        float size_x,
        float size_y,
        float center_x,
        float center_y,
        float pos_x,
        float pos_y,
        float rotation,
        float screen_height_scale,
        float r,
        float g,
        float b,
        float a
    );
} GhRenderService;

/* ============================================================================
 * Standard Service: "gamehub.console" (v1)
 * Engine command execution & ConVar access (e.g. Source Engine / L4D2)
 * ============================================================================ */
#define GH_SERVICE_CONSOLE "gamehub.console"
#define GH_SERVICE_CONSOLE_VERSION 1u

typedef void (GH_CALL *GhConsoleCmdFn)(int32_t argc, const char* const* argv);

typedef struct GhConsoleService {
    uint32_t version;
    uint32_t struct_size;
    void (GH_CALL *exec_command)(const char* command);
    int32_t (GH_CALL *get_cvar_string)(const char* name, char* out_buf, uint32_t buf_size);
    int32_t (GH_CALL *set_cvar_string)(const char* name, const char* value);
    int32_t (GH_CALL *get_cvar_float)(const char* name, float* out_value);
    int32_t (GH_CALL *set_cvar_float)(const char* name, float value);
    int32_t (GH_CALL *register_command)(const char* name, GhConsoleCmdFn cb, const char* help_text);
} GhConsoleService;

/* ============================================================================
 * Required Plugin Entrypoints (exported by every *.ghmod.dll)
 * ============================================================================ */
typedef int32_t (GH_CALL *GhModInitFn)(const GhHostApi* host, const GhModInfo* mod_info);
typedef void    (GH_CALL *GhModShutdownFn)(void);

/* Plugins implement and export:
 *   GH_EXPORT int32_t GH_CALL gh_mod_init(const GhHostApi* host, const GhModInfo* mod_info);
 *   GH_EXPORT void    GH_CALL gh_mod_shutdown(void);
 */

#ifdef __cplusplus
}
#endif

#endif /* GAMEHUB_MOD_API_H */
