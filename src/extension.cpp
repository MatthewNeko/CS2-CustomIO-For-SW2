#ifndef USE_AM_S2SDK
#define USE_AM_S2SDK 1
#endif

#if defined(_MSC_VER)
#pragma warning(push)
#pragma warning(disable : 4005 4100 4127 4189 4201 4244 4245 4267 4324 4389 4458 4505 4702 4996)
#elif defined(__GNUC__) || defined(__clang__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-parameter"
#pragma GCC diagnostic ignored "-Wsign-compare"
#pragma GCC diagnostic ignored "-Wreorder"
#pragma GCC diagnostic ignored "-Wpedantic"
#pragma GCC diagnostic ignored "-Wmissing-field-initializers"
#pragma GCC diagnostic ignored "-Wcast-qual"
#endif

#include <const.h>
#include <shareddefs.h>
#include <entityhandle.h>
#include <playerslot.h>
#include <mathlib/vector.h>
#include <mathlib/mathlib.h>
#include <entity2/entityinstance.h>
#include <entity2/entityidentity.h>
#include <entity2/entitysystem.h>
#include <entity2/globalvars_base.h>
#include <entity2/variant.h>
#include <engine2/inetworkgameserver.h>
#include <engine2/inetworkserverservice.h>
#include <igameevents.h>
#include <interfaces/interfaces.h>
#include <networksystem/networkvar.h>
#include <tier0/globalsymbol.h>
#include <tier0/utlsymbollarge.h>
#include <tier0/tier0_stdlib.h>
#include <tier0/tier0_strtools.h>

#include <swiftlys2/sdk.hpp>

#if defined(_MSC_VER)
#pragma warning(pop)
#elif defined(__GNUC__) || defined(__clang__)
#pragma GCC diagnostic pop
#endif

#include <algorithm>
#include <array>
#include <atomic>
#include <climits>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <optional>
#include <string_view>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

// Header-only s2sdk mathlib constant required without linking /MT mathlib.lib.
const Vector vec3_origin(0.0f, 0.0f, 0.0f);

static constexpr const char* kSharedApiKey = "cs2_customio.api.v1";
static constexpr uint32_t kApiVersion = 1;
static constexpr uint32_t kMaxPlayerSlots = 64;
static constexpr uint32_t kInvalidOffset = 0xFFFFFFFFu;

struct CustomIoApiV1 {
    uint32_t abi_version;
    uint32_t struct_size;
    int32_t (*configure)(
        void* set_entity_name_fn,
        void* set_gravity_scale_fn,
        void* set_move_type_fn,
        int32_t io_debug) noexcept;
    void (*set_debug)(int32_t enabled) noexcept;
    void (*shutdown)() noexcept;
};

using SetEntityNameFn = void (*)(CEntityIdentity* ceid, const char* name) noexcept;
using SetGravityScaleFn = void (*)(CEntityInstance* ent, float gravity) noexcept;
using SetMoveTypeFn = void (*)(CEntityInstance* ent, MoveType_t move_type, MoveCollide_t move_collide) noexcept;
using SetModelFn = void (*)(CEntityInstance* ent, const char* model) noexcept;
using TeleportFn = void (*)(CEntityInstance* ent, const Vector* pos, const QAngle* ang, const Vector* vel) noexcept;
using ProcessMovementFn = void (*)(void* movement_services, void* move_data) noexcept;
using AcceptInputFn = bool (*)(
    CEntityIdentity* ceid,
    CUtlSymbolLarge* input_name,
    CEntityInstance* activator,
    CEntityInstance* caller,
    CVariant* value,
    void* a6,
    void* a7) noexcept;

#ifdef _WIN32
struct Win64UnwindInfo {
    uint8_t version_and_flags;
    uint8_t size_of_prolog;
    uint8_t count_of_codes;
    uint8_t frame_register_and_offset;
};

// MSVC PGO / shrink-wrapping can leave SW2 string/convar gamedata lookups pointing at a chained
// cold RUNTIME_FUNCTION fragment. Walk indirect & UNW_FLAG_CHAININFO entries to recover the root.
static void* resolve_pe_root_function_entry(void* addr) noexcept
{
    if (!addr)
        return nullptr;

    DWORD64 image_base = 0;
    PRUNTIME_FUNCTION rf = RtlLookupFunctionEntry(
        reinterpret_cast<DWORD64>(addr), &image_base, nullptr);
    if (!rf || image_base == 0)
        return addr;

    uint32_t hops = 0;
    while (rf && hops < 16u) {
        while (rf && (rf->UnwindData & 1u) != 0u && hops < 16u) {
            rf = reinterpret_cast<PRUNTIME_FUNCTION>(
                static_cast<uintptr_t>(image_base + (rf->UnwindData & ~1u)));
            ++hops;
        }
        if (!rf || hops >= 16u)
            break;

        const auto* uw = reinterpret_cast<const Win64UnwindInfo*>(
            static_cast<uintptr_t>(image_base + rf->UnwindData));
        const uint8_t flags = static_cast<uint8_t>(uw->version_and_flags >> 3u);
        if ((flags & 0x04u) == 0u) // UNW_FLAG_CHAININFO
            break;
        const uint32_t codes_aligned = (static_cast<uint32_t>(uw->count_of_codes) + 1u) & ~1u;
        rf = reinterpret_cast<PRUNTIME_FUNCTION>(
            reinterpret_cast<uintptr_t>(uw) + 4u + static_cast<uintptr_t>(codes_aligned) * 2u);
        ++hops;
    }

    return rf
        ? reinterpret_cast<void*>(static_cast<uintptr_t>(image_base + rf->BeginAddress))
        : addr;
}
#else
static void* resolve_pe_root_function_entry(void* addr) noexcept
{
    return addr;
}
#endif

template <typename T>
static T* field_ptr(void* obj, uint32_t offset) noexcept
{
    return reinterpret_cast<T*>(static_cast<uint8_t*>(obj) + offset);
}

static void notify_state_changed(
    const sw::Core& core, void* obj, const char* cls, const char* field) noexcept
{
    (void)core.Schema().SetStateChanged(obj, cls, field);
}

static const char* entity_designer(const sw::Core& core, CEntityInstance* ent) noexcept
{
    const auto d = core.Entity().GetDesignerName(ent);
    return d ? d->data() : "";
}

static int32_t parse_int32(const char* s) noexcept
{
    return static_cast<int32_t>(std::clamp<::int64>(Q_atoi(s), INT32_MIN, INT32_MAX));
}

static float parse_float32(const char* s) noexcept
{
    return static_cast<float>(Q_atof(s));
}

static bool is_text_variant(const CVariant* v) noexcept
{
    if (!v)
        return false;
    const auto t = static_cast<fieldtype_t>(v->GetType());
    return t == FIELD_CSTRING || t == FIELD_STRING;
}

static const char* variant_to_text(const CVariant* v) noexcept
{
    if (!v)
        return nullptr;
    switch (static_cast<fieldtype_t>(v->GetType())) {
    case FIELD_CSTRING:
        return static_cast<const char*>(*v);
    case FIELD_STRING: {
        string_t st{};
        return v->AssignTo(&st) ? st.ToCStr() : nullptr;
    }
    default:
        return nullptr;
    }
}

static int32_t variant_to_int(const CVariant* v) noexcept
{
    if (!v)
        return 0;
    if (is_text_variant(v)) {
        const char* s = variant_to_text(v);
        return s ? parse_int32(s) : 0;
    }

    switch (static_cast<fieldtype_t>(v->GetType())) {
    case FIELD_BOOLEAN:
        return static_cast<bool>(*v) ? 1 : 0;
    case FIELD_CHARACTER:
        return static_cast<int32_t>(static_cast<char>(*v));
    case FIELD_INT16:
        return static_cast<int32_t>(static_cast<int16_t>(*v));
    case FIELD_UINT16:
        return static_cast<int32_t>(static_cast<uint16_t>(*v));
    case FIELD_INT32:
        return static_cast<int32_t>(*v);
    case FIELD_UINT32:
        return static_cast<int32_t>(static_cast<uint32_t>(*v));
    case FIELD_INT64:
        // Cast via Valve ::int64 (long long) to avoid LP64 overload ambiguity against int64_t (long).
        return static_cast<int32_t>(std::clamp<int64_t>(
            static_cast<int64_t>(static_cast<::int64>(*v)), INT32_MIN, INT32_MAX));
    case FIELD_UINT64:
        return static_cast<int32_t>(std::min<uint64_t>(
            static_cast<uint64_t>(static_cast<::uint64>(*v)), static_cast<uint64_t>(INT32_MAX)));
    case FIELD_FLOAT32: {
        const float f = static_cast<float>(*v);
        if (!std::isfinite(f))
            return 0;
        if (f >= 2147483647.0f)
            return INT32_MAX;
        if (f <= -2147483648.0f)
            return INT32_MIN;
        return static_cast<int32_t>(f);
    }
    case FIELD_FLOAT64: {
        const double d = static_cast<double>(*v);
        if (!std::isfinite(d))
            return 0;
        if (d >= 2147483647.0)
            return INT32_MAX;
        if (d <= -2147483648.0)
            return INT32_MIN;
        return static_cast<int32_t>(d);
    }
    default:
        return 0;
    }
}

class CustomIOExtension;
static std::atomic<CustomIOExtension*> g_ext{nullptr};

class CustomIOExtension final : public sw::Extension {
public:
    CustomIOExtension() noexcept
    {
        speed_mods_.fill(1.0f);
    }

    std::string_view Name() const noexcept override { return "cs2_customio"; }
    std::string_view Version() const noexcept override { return "2.0.0"; }
    std::string_view Author() const noexcept override { return "DarkerZ, LynchMus & ZombiEden"; }
    std::string_view Description() const noexcept override
    {
        return "Fixes missing CSS/CS:GO keyvalues and custom inputs natively for SwiftlyS2";
    }

    sw::Result<void> OnLoad(sw::Core core) override
    {
        auto res = LoadInner(core);
        if (!res) {
            Msg("[cs2_customio] Load failed (status=%d): %s\n",
                static_cast<int>(res.error().code()),
                res.error().msg().c_str());
        }
        return res;
    }

    sw::Result<void> LoadInner(sw::Core core)
    {
        core_ = core;

        auto nss_res = core.Memory().GetValveInterface(NETWORKSERVERSERVICE_INTERFACE_VERSION);
        if (!nss_res || !*nss_res)
            return std::unexpected(sw::Error(SW_E_FAILED, "Failed to resolve INetworkServerService interface"));
        network_server_service_ = static_cast<INetworkServerService*>(*nss_res);

        char schema_err[256]{};
        if (!offsets_.ResolveAll(*core_, schema_err, sizeof(schema_err)))
            return std::unexpected(sw::Error(SW_E_FAILED, schema_err[0] ? schema_err : "Schema resolution failed"));

        auto teleport_off = core.Memory().GameDataGetOffset("CBaseEntity::Teleport");
        if (!teleport_off)
            return std::unexpected(teleport_off.error());
        teleport_vtable_index_ = *teleport_off;

        auto set_model_addr = core.Memory().GameDataResolveSignature("CBaseModelEntity::SetModel");
        if (!set_model_addr)
            return std::unexpected(set_model_addr.error());
        set_model_fn_ = reinterpret_cast<SetModelFn>(resolve_pe_root_function_entry(*set_model_addr));

        auto pm_addr = core.Memory().GameDataResolveSignature("CCSPlayer_MovementServices::ProcessMovement");
        if (!pm_addr)
            return std::unexpected(pm_addr.error());
        pm_root_ = resolve_pe_root_function_entry(*pm_addr);

        auto ai_addr = core.Memory().GameDataResolveSignature("CEntityIdentity::AcceptInput");
        if (!ai_addr)
            return std::unexpected(ai_addr.error());
        ai_root_ = resolve_pe_root_function_entry(*ai_addr);

        auto gem_sig = core.Memory().GameDataResolveSignature("CSource2Server::g_GameEventManager");
        if (!gem_sig)
            return std::unexpected(gem_sig.error());
        {
            auto addr = reinterpret_cast<uintptr_t>(*gem_sig) + 3u;
            int32_t disp = 0;
            std::memcpy(&disp, reinterpret_cast<const void*>(addr), sizeof(disp));
            addr += 4u + static_cast<intptr_t>(disp);
            game_event_manager_ptr_ = reinterpret_cast<IGameEventManager2**>(addr);
        }

        // Publish API table only after host gamedata and schema offsets are ready.
        // Hooks stay inactive until the managed shell calls configure() with signatures.jsonc pointers.
        g_ext.store(this, std::memory_order_release);
        auto pub = core.Shared().SetSharedPointer(kSharedApiKey, &g_api_v1_);
        if (!pub)
            return std::unexpected(pub.error());
        return {};
    }

    int32_t Configure(void* set_name, void* set_gravity, void* set_movetype, int32_t io_debug) noexcept
    {
        if (!core_ || !pm_root_ || !ai_root_ || !set_name || !set_gravity || !set_movetype)
            return -1;

        set_entity_name_fn_ = reinterpret_cast<SetEntityNameFn>(resolve_pe_root_function_entry(set_name));
        set_gravity_scale_fn_ = reinterpret_cast<SetGravityScaleFn>(resolve_pe_root_function_entry(set_gravity));
        set_move_type_fn_ = reinterpret_cast<SetMoveTypeFn>(resolve_pe_root_function_entry(set_movetype));
        io_debug_.store(io_debug != 0, std::memory_order_relaxed);

        if (hooks_active_)
            return 0;

        auto pm_hook = core_->Memory().HookAddress<ProcessMovementFn>(pm_root_, &Detour_ProcessMovement);
        if (!pm_hook) {
            ShutdownHooks();
            return -1;
        }
        process_movement_hook_ = std::move(*pm_hook);

        auto ai_hook = core_->Memory().HookAddress<AcceptInputFn>(ai_root_, &Detour_AcceptInput);
        if (!ai_hook) {
            ShutdownHooks();
            return -1;
        }
        accept_input_hook_ = std::move(*ai_hook);

        auto map_load = core_->Event().OnMapLoad<&CustomIOExtension::OnMapLoad>(this);
        if (!map_load) {
            ShutdownHooks();
            return -1;
        }
        map_load_listener_ = std::move(*map_load);

        auto map_unload = core_->Event().OnMapUnload<&CustomIOExtension::OnMapUnload>(this);
        if (!map_unload) {
            ShutdownHooks();
            return -1;
        }
        map_unload_listener_ = std::move(*map_unload);

        auto put_in = core_->Event().OnClientPutInServer<&CustomIOExtension::OnClientPutInServer>(this);
        if (!put_in) {
            ShutdownHooks();
            return -1;
        }
        put_in_server_listener_ = std::move(*put_in);

        auto disconn = core_->Event().OnClientDisconnected<&CustomIOExtension::OnClientDisconnected>(this);
        if (!disconn) {
            ShutdownHooks();
            return -1;
        }
        disconnected_listener_ = std::move(*disconn);

        // Register immediately for hot-loads on a live map; OnMapLoad retries after cold boot.
        EnsureSpawnEventListener(false);
        ResetAllSpeedMods();
        hooks_active_ = true;
        return 0;
    }

    void ShutdownHooks() noexcept
    {
        if (spawn_listener_registered_ && game_event_manager_ptr_) {
            if (IGameEventManager2* mgr = *game_event_manager_ptr_)
                mgr->RemoveListener(&spawn_listener_);
            spawn_listener_registered_ = false;
        }

        (void)disconnected_listener_.Reset();
        (void)put_in_server_listener_.Reset();
        (void)map_unload_listener_.Reset();
        (void)map_load_listener_.Reset();

        (void)accept_input_hook_.Reset();
        (void)process_movement_hook_.Reset();

        ResetAllSpeedMods();
        set_entity_name_fn_ = nullptr;
        set_gravity_scale_fn_ = nullptr;
        set_move_type_fn_ = nullptr;
        hooks_active_ = false;
    }

    void OnUnload() override
    {
        if (core_)
            (void)core_->Shared().RemoveSharedPointer(kSharedApiKey);
        g_ext.store(nullptr, std::memory_order_release);

        ShutdownHooks();

        game_event_manager_ptr_ = nullptr;
        set_model_fn_ = nullptr;
        pm_root_ = nullptr;
        ai_root_ = nullptr;
        teleport_vtable_index_ = 0;
        network_server_service_ = nullptr;
    }

private:
    struct SchemaOffsets {
        uint32_t base_max_health = kInvalidOffset;
        uint32_t base_health = kInvalidOffset;
        uint32_t base_life_state = kInvalidOffset;
        uint32_t base_move_collide = kInvalidOffset;
        uint32_t base_collision = kInvalidOffset;
        uint32_t base_base_velocity = kInvalidOffset;
        uint32_t base_target = kInvalidOffset;
        uint32_t base_time_scale = kInvalidOffset;
        uint32_t base_friction = kInvalidOffset;
        uint32_t model_clr_render = kInvalidOffset;
        uint32_t trigger_filter_name = kInvalidOffset;
        uint32_t trigger_filter_handle = kInvalidOffset;
        uint32_t maker_template = kInvalidOffset;
        uint32_t thruster_force = kInvalidOffset;
        uint32_t hurt_damage = kInvalidOffset;
        uint32_t hurt_damage_type = kInvalidOffset;
        uint32_t hurt_radius = kInvalidOffset;
        uint32_t logic_case_array = kInvalidOffset;
        uint32_t hud_hint_message = kInvalidOffset;
        uint32_t controller_score = kInvalidOffset;
        uint32_t pawn_original_controller = kInvalidOffset;
        uint32_t pawn_velocity_modifier = kInvalidOffset;
        uint32_t component_chain_entity = kInvalidOffset;

        [[nodiscard]] bool ResolveAll(const sw::Core& core, char* err_buf, uint32_t err_cap) noexcept
        {
            struct Entry {
                uint32_t* out;
                const char* cls;
                const char* field;
            };
            const Entry entries[] = {
                {&base_max_health, "CBaseEntity", "m_iMaxHealth"},
                {&base_health, "CBaseEntity", "m_iHealth"},
                {&base_life_state, "CBaseEntity", "m_lifeState"},
                {&base_move_collide, "CBaseEntity", "m_MoveCollide"},
                {&base_collision, "CBaseEntity", "m_pCollision"},
                {&base_base_velocity, "CBaseEntity", "m_vecBaseVelocity"},
                {&base_target, "CBaseEntity", "m_target"},
                {&base_time_scale, "CBaseEntity", "m_flTimeScale"},
                {&base_friction, "CBaseEntity", "m_flFriction"},
                {&model_clr_render, "CBaseModelEntity", "m_clrRender"},
                {&trigger_filter_name, "CBaseTrigger", "m_iFilterName"},
                {&trigger_filter_handle, "CBaseTrigger", "m_hFilter"},
                {&maker_template, "CEnvEntityMaker", "m_iszTemplate"},
                {&thruster_force, "CPhysForce", "m_force"},
                {&hurt_damage, "CPointHurt", "m_nDamage"},
                {&hurt_damage_type, "CPointHurt", "m_bitsDamageType"},
                {&hurt_radius, "CPointHurt", "m_flRadius"},
                {&logic_case_array, "CLogicCase", "m_nCase"},
                {&hud_hint_message, "CEnvHudHint", "m_iszMessage"},
                {&controller_score, "CCSPlayerController", "m_iScore"},
                {&pawn_original_controller, "CCSPlayerPawnBase", "m_hOriginalController"},
                {&pawn_velocity_modifier, "CCSPlayerPawn", "m_flVelocityModifier"},
                {&component_chain_entity, "CPlayerPawnComponent", "__m_pChainEntity"},
            };
            for (const auto& e : entries) {
                auto res = core.Schema().GetOffset(e.cls, e.field);
                if (!res) {
                    if (err_buf && err_cap > 0) {
                        std::snprintf(err_buf, err_cap,
                            "Missing required CS2 schema offset: %s::%s", e.cls, e.field);
                    }
                    return false;
                }
                *e.out = *res;
            }
            return true;
        }
    };

    class PlayerSpawnListener final : public IGameEventListener2 {
    public:
        explicit PlayerSpawnListener(CustomIOExtension* owner) noexcept : owner_(owner) {}

        void FireGameEvent(IGameEvent* event) noexcept override
        {
            if (!event || !owner_)
                return;
            static const GameEventKeySymbol_t kUserId("userid");
            const int slot = event->GetPlayerSlot(kUserId).Get();
            if (slot >= 0 && static_cast<uint32_t>(slot) < kMaxPlayerSlots)
                owner_->ResetSpeedMod(static_cast<uint32_t>(slot));
        }

    private:
        CustomIOExtension* owner_;
    };

    void SetSpeedMod(uint32_t slot, float speed) noexcept
    {
        if (slot >= kMaxPlayerSlots || !std::isfinite(speed))
            return;
        const float prev = speed_mods_[slot];
        if (prev == speed)
            return;
        const bool was_active = (prev != 1.0f);
        const bool now_active = (speed != 1.0f);
        speed_mods_[slot] = speed;
        if (!was_active && now_active)
            active_speed_count_.fetch_add(1u, std::memory_order_relaxed);
        else if (was_active && !now_active)
            active_speed_count_.fetch_sub(1u, std::memory_order_relaxed);
    }

    void ResetSpeedMod(uint32_t slot) noexcept
    {
        SetSpeedMod(slot, 1.0f);
    }

    void ResetAllSpeedMods() noexcept
    {
        speed_mods_.fill(1.0f);
        active_speed_count_.store(0u, std::memory_order_relaxed);
    }

    // CRITICAL ($swiftlys2-toolkit §4.1): core_ must be declared BEFORE all RAII hooks & listeners
    // so member destruction tears hooks/listeners down while core_ is still alive.
    std::optional<sw::Core> core_;

    sw::AddressHook<ProcessMovementFn> process_movement_hook_;
    sw::AddressHook<AcceptInputFn> accept_input_hook_;

    sw::EventListener map_load_listener_;
    sw::EventListener map_unload_listener_;
    sw::EventListener put_in_server_listener_;
    sw::EventListener disconnected_listener_;

    PlayerSpawnListener spawn_listener_{this};
    IGameEventManager2** game_event_manager_ptr_ = nullptr;
    bool spawn_listener_registered_ = false;

    INetworkServerService* network_server_service_ = nullptr;
    SetEntityNameFn set_entity_name_fn_ = nullptr;
    SetGravityScaleFn set_gravity_scale_fn_ = nullptr;
    SetMoveTypeFn set_move_type_fn_ = nullptr;
    SetModelFn set_model_fn_ = nullptr;
    void* pm_root_ = nullptr;
    void* ai_root_ = nullptr;
    uint32_t teleport_vtable_index_ = 0;
    bool hooks_active_ = false;
    std::atomic<bool> io_debug_{false};

    static int32_t Api_Configure(
        void* set_entity_name_fn,
        void* set_gravity_scale_fn,
        void* set_move_type_fn,
        int32_t io_debug) noexcept
    {
        auto* ext = g_ext.load(std::memory_order_acquire);
        return ext ? ext->Configure(set_entity_name_fn, set_gravity_scale_fn, set_move_type_fn, io_debug) : -1;
    }

    static void Api_SetDebug(int32_t enabled) noexcept
    {
        if (auto* ext = g_ext.load(std::memory_order_acquire))
            ext->io_debug_.store(enabled != 0, std::memory_order_relaxed);
    }

    static void Api_Shutdown() noexcept
    {
        if (auto* ext = g_ext.load(std::memory_order_acquire))
            ext->ShutdownHooks();
    }

    static inline CustomIoApiV1 g_api_v1_{
        kApiVersion,
        static_cast<uint32_t>(sizeof(CustomIoApiV1)),
        &Api_Configure,
        &Api_SetDebug,
        &Api_Shutdown,
    };

    SchemaOffsets offsets_{};
    std::array<float, kMaxPlayerSlots> speed_mods_{};
    std::atomic<uint32_t> active_speed_count_{0};

    [[nodiscard]] CGlobalVars* GetGlobals() const noexcept
    {
        if (!network_server_service_)
            return nullptr;
        // CNetworkGameServerBase's primary base at offset 0 is INetworkGameServer; avoid including
        // networkgameserverbase.h because it pulls serversideclientbase.h -> netmessages.pb.h.
        auto* server = reinterpret_cast<INetworkGameServer*>(network_server_service_->GetIGameServer());
        if (!server)
            return nullptr;
        CGlobalVars* globals = server->GetGlobals();
        if (reinterpret_cast<uintptr_t>(globals) < 0x10000u)
            return nullptr;
        if (globals->maxClients <= 0 || globals->maxClients > static_cast<int>(kMaxPlayerSlots))
            return nullptr;
        return globals;
    }

    void CallTeleport(CEntityInstance* ent, const Vector* pos, const QAngle* ang, const Vector* vel) const noexcept
    {
        if (!ent || teleport_vtable_index_ == 0)
            return;
        auto* vtable = *reinterpret_cast<void***>(ent);
        if (!vtable)
            return;
        auto fn = reinterpret_cast<TeleportFn>(vtable[teleport_vtable_index_]);
        if (fn)
            fn(ent, pos, ang, vel);
    }

    [[nodiscard]] int32_t ResolveSlotFromPawn(CEntityInstance* pawn) const noexcept
    {
        if (!core_ || !pawn || !core_->Entity().IsValid(pawn))
            return -1;
        const auto h_ctrl = *field_ptr<CEntityHandle>(pawn, offsets_.pawn_original_controller);
        if (!h_ctrl.IsValid())
            return -1;
        const uint32_t idx = static_cast<uint32_t>(h_ctrl.GetEntryIndex());
        if (idx < 1u || idx > kMaxPlayerSlots)
            return -1;
        if (!core_->Entity().IsHandleValid(h_ctrl))
            return -1;
        return static_cast<int32_t>(idx - 1u);
    }

    [[nodiscard]] CEntityInstance* EntityToPlayerPawn(CEntityInstance* ent) const noexcept
    {
        if (!core_ || !ent || !core_->Entity().IsValid(ent))
            return nullptr;
        return std::strcmp(entity_designer(*core_, ent), "player") == 0 ? ent : nullptr;
    }

    [[nodiscard]] CEntityInstance* EntityToPlayerController(CEntityInstance* ent) const noexcept
    {
        CEntityInstance* pawn = EntityToPlayerPawn(ent);
        if (!pawn)
            return nullptr;
        const auto h_ctrl = *field_ptr<CEntityHandle>(pawn, offsets_.pawn_original_controller);
        if (!h_ctrl.IsValid())
            return nullptr;
        return core_->Entity().GetByHandle(h_ctrl);
    }

    [[nodiscard]] CEntityInstance* FindEntityByName(const char* target_name) const noexcept
    {
        if (!core_ || !target_name || !*target_name)
            return nullptr;
        CEntityInstance* found = nullptr;
        (void)core_->Entity().ForEach<CEntityInstance, 64>([&](CEntityInstance* ent) noexcept {
            const auto name = core_->Entity().GetName(ent);
            if (name && !name->empty() && V_CompareNameWithWildcards(target_name, name->data(), false) == 0) {
                found = ent;
                return false;
            }
            return true;
        });
        return found;
    }

    [[nodiscard]] CUtlSymbolLarge AllocPooledString(const char* str) const noexcept
    {
        if (!core_ || !str || !*str)
            return CUtlSymbolLarge{};
        auto* es = reinterpret_cast<CEntitySystem*>(core_->Entity().GetEntitySystem());
        if (!es)
            return CUtlSymbolLarge{};
        return es->m_Symbols.AddString(str);
    }

    [[nodiscard]] static CUtlSymbolLarge AllocCaseSensitiveString(const char* str) noexcept
    {
        if (!str || !*str)
            return CUtlSymbolLarge{};
        const CGlobalSymbolCaseSensitive sym = MakeGlobalSymbolCaseSensitive(str);
        return sym.IsValid() ? CUtlSymbolLarge(sym.String()) : CUtlSymbolLarge{};
    }

    void EnsureSpawnEventListener(bool warn_on_fail = false) noexcept
    {
        if (!game_event_manager_ptr_) {
            if (warn_on_fail)
                Msg("[cs2_customio] Warning: failed to register player_spawn listener\n");
            return;
        }
        IGameEventManager2* mgr = *game_event_manager_ptr_;
        if (!mgr) {
            if (warn_on_fail)
                Msg("[cs2_customio] Warning: failed to register player_spawn listener\n");
            return;
        }
        if (!mgr->FindListener(&spawn_listener_, "player_spawn"))
            (void)mgr->AddListener(&spawn_listener_, "player_spawn", true);
        spawn_listener_registered_ = mgr->FindListener(&spawn_listener_, "player_spawn");
        if (warn_on_fail && !spawn_listener_registered_)
            Msg("[cs2_customio] Warning: failed to register player_spawn listener\n");
    }

    void OnMapLoad(std::string_view /*map_name*/) noexcept
    {
        EnsureSpawnEventListener(true);
    }

    void OnMapUnload(std::string_view /*map_name*/) noexcept
    {
        ResetAllSpeedMods();
    }

    void OnClientPutInServer(sw::PlayerSlot slot, sw::ClientKind /*kind*/) noexcept
    {
        const int32_t s = slot.Get();
        if (s >= 0 && static_cast<uint32_t>(s) < kMaxPlayerSlots)
            ResetSpeedMod(static_cast<uint32_t>(s));
    }

    void OnClientDisconnected(sw::PlayerSlot slot, int32_t /*reason*/) noexcept
    {
        const int32_t s = slot.Get();
        if (s >= 0 && static_cast<uint32_t>(s) < kMaxPlayerSlots)
            ResetSpeedMod(static_cast<uint32_t>(s));
    }

    bool HandleKeyValue(
        CEntityIdentity* ceid,
        CEntityInstance* ent,
        const char* input_name,
        const char* raw_value) noexcept
    {
        if (!core_)
            return false;

        if (io_debug_.load(std::memory_order_relaxed))
            Msg("[CustomIO]: %s %s\n", input_name, raw_value);

        char buf[512];
        const std::size_t len = std::strlen(raw_value);
        if (len == 0 || len >= sizeof(buf))
            return false;
        std::memcpy(buf, raw_value, len + 1);

        // Strict single-space split matching upstream Source2ZE/CS2Fixes StringSplit(param, " ").
        const char* tok[5]{};
        std::size_t n = 0;
        for (char* p = buf; n < 5;) {
            tok[n++] = p;
            char* sp = std::strchr(p, ' ');
            if (!sp)
                break;
            *sp = '\0';
            p = sp + 1;
        }
        if (n < 2 || tok[0][0] == '\0')
            return false;

        const char* key = tok[0];
        const char* designer = entity_designer(*core_, ent);

        if (V_stricmp(key, "targetname") == 0) {
            if (n != 2)
                return false;
            if (set_entity_name_fn_)
                set_entity_name_fn_(ceid, tok[1]);
            return true;
        }
        if (V_stricmp(key, "origin") == 0) {
            if (n != 4)
                return false;
            const Vector origin(
                std::clamp(parse_float32(tok[1]), -16384.0f, 16384.0f),
                std::clamp(parse_float32(tok[2]), -16384.0f, 16384.0f),
                std::clamp(parse_float32(tok[3]), -16384.0f, 16384.0f));
            CallTeleport(ent, &origin, nullptr, nullptr);
            return true;
        }
        if (V_stricmp(key, "angles") == 0) {
            if (n != 4)
                return false;
            const QAngle angles(
                std::clamp(parse_float32(tok[1]), -360.0f, 360.0f),
                std::clamp(parse_float32(tok[2]), -360.0f, 360.0f),
                std::clamp(parse_float32(tok[3]), -360.0f, 360.0f));
            CallTeleport(ent, nullptr, &angles, nullptr);
            return true;
        }
        if (V_stricmp(key, "max_health") == 0) {
            if (n != 2)
                return false;
            *field_ptr<int32_t>(ent, offsets_.base_max_health) = std::clamp<int32_t>(parse_int32(tok[1]), 0, INT32_MAX);
            notify_state_changed(*core_, ent, "CBaseEntity", "m_iMaxHealth");
            return true;
        }
        if (V_stricmp(key, "health") == 0) {
            if (n != 2)
                return false;
            *field_ptr<int32_t>(ent, offsets_.base_health) = std::clamp<int32_t>(parse_int32(tok[1]), 0, INT32_MAX);
            notify_state_changed(*core_, ent, "CBaseEntity", "m_iHealth");
            return true;
        }
        if (V_stricmp(key, "movetype") == 0) {
            if (n != 2)
                return false;
            if (set_move_type_fn_) {
                const int32_t mt = std::clamp<int32_t>(
                    parse_int32(tok[1]),
                    static_cast<int32_t>(MOVETYPE_NONE),
                    static_cast<int32_t>(MOVETYPE_LAST));
                const MoveCollide_t move_collide = *field_ptr<MoveCollide_t>(ent, offsets_.base_move_collide);
                set_move_type_fn_(ent, static_cast<MoveType_t>(mt), move_collide);
            }
            return true;
        }
        if (V_stricmp(key, "entitytemplate") == 0) {
            if (n != 2)
                return false;
            if (V_stricmp(designer, "env_entity_maker") == 0 && tok[1][0] != '\0')
                *field_ptr<CUtlSymbolLarge>(ent, offsets_.maker_template) = AllocPooledString(tok[1]);
            return true;
        }
        if (V_stricmp(key, "basevelocity") == 0) {
            if (n != 4)
                return false;
            auto* vel = field_ptr<Vector>(ent, offsets_.base_base_velocity);
            vel->x = std::clamp(parse_float32(tok[1]), -4096.0f, 4096.0f);
            vel->y = std::clamp(parse_float32(tok[2]), -4096.0f, 4096.0f);
            vel->z = std::clamp(parse_float32(tok[3]), -4096.0f, 4096.0f);
            notify_state_changed(*core_, ent, "CBaseEntity", "m_vecBaseVelocity");
            return true;
        }
        if (V_stricmp(key, "absvelocity") == 0) {
            if (n != 4)
                return false;
            const Vector vel(
                std::clamp(parse_float32(tok[1]), -4096.0f, 4096.0f),
                std::clamp(parse_float32(tok[2]), -4096.0f, 4096.0f),
                std::clamp(parse_float32(tok[3]), -4096.0f, 4096.0f));
            CallTeleport(ent, nullptr, nullptr, &vel);
            return true;
        }
        if (V_stricmp(key, "target") == 0) {
            if (n != 2)
                return false;
            if (CEntityInstance* target = FindEntityByName(tok[1]); target && target->m_pEntity)
                *field_ptr<CUtlSymbolLarge>(ent, offsets_.base_target) = target->m_pEntity->m_name;
            return true;
        }
        if (V_stricmp(key, "filtername") == 0) {
            if (n != 2)
                return false;
            if (V_strnicmp(designer, "trigger_", 8) != 0)
                return true;
            CEntityInstance* target = FindEntityByName(tok[1]);
            if (!target || !target->m_pEntity)
                return true;
            if (V_strnicmp(entity_designer(*core_, target), "filter_", 7) != 0)
                return true;
            *field_ptr<CUtlSymbolLarge>(ent, offsets_.trigger_filter_name) = target->m_pEntity->m_name;
            *field_ptr<CEntityHandle>(ent, offsets_.trigger_filter_handle) = target->m_pEntity->GetRefEHandle();
            return true;
        }
        if (V_stricmp(key, "force") == 0) {
            if (n != 2)
                return false;
            if (V_stricmp(designer, "phys_thruster") == 0)
                *field_ptr<float>(ent, offsets_.thruster_force) = parse_float32(tok[1]);
            return true;
        }
        if (V_stricmp(key, "gravity") == 0) {
            if (n != 2)
                return false;
            if (set_gravity_scale_fn_) {
                // Call native SetGravityScale directly without pre-writing m_flGravityScale;
                // CS2's SetGravityScale early-returns when old == new.
                set_gravity_scale_fn_(ent, parse_float32(tok[1]));
            }
            return true;
        }
        if (V_stricmp(key, "timescale") == 0) {
            if (n != 2)
                return false;
            *field_ptr<float>(ent, offsets_.base_time_scale) = parse_float32(tok[1]);
            notify_state_changed(*core_, ent, "CBaseEntity", "m_flTimeScale");
            return true;
        }
        if (V_stricmp(key, "friction") == 0) {
            if (n != 2)
                return false;
            *field_ptr<float>(ent, offsets_.base_friction) = parse_float32(tok[1]);
            notify_state_changed(*core_, ent, "CBaseEntity", "m_flFriction");
            return true;
        }
        if (V_stricmp(key, "speed") == 0) {
            if (n != 2)
                return false;
            if (CEntityInstance* pawn = EntityToPlayerPawn(ent)) {
                const int32_t slot = ResolveSlotFromPawn(pawn);
                if (slot >= 0)
                    SetSpeedMod(static_cast<uint32_t>(slot), parse_float32(tok[1]));
            }
            return true;
        }
        if (V_stricmp(key, "runspeed") == 0) {
            if (n != 2)
                return false;
            if (CEntityInstance* pawn = EntityToPlayerPawn(ent)) {
                *field_ptr<float>(pawn, offsets_.pawn_velocity_modifier) = parse_float32(tok[1]);
                notify_state_changed(*core_, pawn, "CCSPlayerPawn", "m_flVelocityModifier");
            }
            return true;
        }
        if (V_stricmp(key, "damage") == 0) {
            if (n != 2)
                return false;
            if (V_stricmp(designer, "point_hurt") == 0)
                *field_ptr<int32_t>(ent, offsets_.hurt_damage) = std::clamp<int32_t>(parse_int32(tok[1]), 0, INT32_MAX);
            return true;
        }
        if (V_stricmp(key, "damagetype") == 0) {
            if (n != 2)
                return false;
            if (V_stricmp(designer, "point_hurt") == 0)
                *field_ptr<int32_t>(ent, offsets_.hurt_damage_type) = std::clamp<int32_t>(parse_int32(tok[1]), 0, INT32_MAX);
            return true;
        }
        if (V_stricmp(key, "damageradius") == 0) {
            if (n != 2)
                return false;
            if (V_stricmp(designer, "point_hurt") == 0)
                *field_ptr<float>(ent, offsets_.hurt_radius) = parse_float32(tok[1]);
            return true;
        }
        if (V_strnicmp(key, "case", 4) == 0) {
            if (n != 2)
                return false;
            if (V_stricmp(designer, "logic_case") == 0 &&
                key[4] >= '0' && key[4] <= '9' &&
                key[5] >= '0' && key[5] <= '9' &&
                key[6] == '\0') {
                const int32_t case_idx = (key[4] - '0') * 10 + (key[5] - '0');
                if (case_idx >= 1 && case_idx <= 32 && tok[1][0] != '\0') {
                    auto* cases = field_ptr<CUtlSymbolLarge>(ent, offsets_.logic_case_array);
                    cases[case_idx - 1] = AllocPooledString(tok[1]);
                }
            }
            return true;
        }
        return false;
    }

    bool HandleAddScore(CEntityInstance* ent, const CVariant* value) noexcept
    {
        if (!core_)
            return false;
        CEntityInstance* ctrl = EntityToPlayerController(ent);
        if (!ctrl)
            return false;
        const int32_t delta = variant_to_int(value);
        auto* score = field_ptr<int32_t>(ctrl, offsets_.controller_score);
        *score += delta;
        notify_state_changed(*core_, ctrl, "CCSPlayerController", "m_iScore");
        return true;
    }

    bool HandleSetMessage(CEntityInstance* ent, const CVariant* value) noexcept
    {
        if (!core_)
            return false;
        if (V_stricmp(entity_designer(*core_, ent), "env_hudhint") != 0)
            return false;
        if (is_text_variant(value)) {
            if (const char* val = variant_to_text(value); val && *val)
                *field_ptr<CUtlSymbolLarge>(ent, offsets_.hud_hint_message) = AllocCaseSensitiveString(val);
        }
        return true;
    }

    bool HandleSetModel(CEntityInstance* ent, const CVariant* value) noexcept
    {
        if (!core_ || !set_model_fn_)
            return false;
        // Upstream Source2ZE/CS2Fixes AsBaseModelEntity(): require non-null m_pCollision.
        if (*field_ptr<void*>(ent, offsets_.base_collision) == nullptr)
            return false;
        if (is_text_variant(value)) {
            if (const char* val = variant_to_text(value); val && *val) {
                if (EntityToPlayerPawn(ent)) {
                    // Match PrepareMapSetModel: reset RGB to white while preserving alpha.
                    auto* clr = field_ptr<uint8_t>(ent, offsets_.model_clr_render);
                    clr[0] = 255;
                    clr[1] = 255;
                    clr[2] = 255;
                    notify_state_changed(*core_, ent, "CBaseModelEntity", "m_clrRender");
                }
                set_model_fn_(ent, val);
            }
        }
        return true;
    }

    static void Detour_ProcessMovement(void* movement_services, void* move_data) noexcept
    {
        auto* ext = g_ext.load(std::memory_order_acquire);
        const auto orig = ext ? ext->process_movement_hook_.Original() : nullptr;
        if (!orig)
            return;

        // Ultra-fast idle path: when no player has speed != 1.0f, skip all schema/handle work.
        if (ext->active_speed_count_.load(std::memory_order_relaxed) == 0 || !movement_services) [[likely]] {
            orig(movement_services, move_data);
            return;
        }

        auto* chainer = reinterpret_cast<CNetworkVarChainer*>(
            static_cast<uint8_t*>(movement_services) + ext->offsets_.component_chain_entity);
        CEntityInstance* pawn = chainer ? static_cast<CEntityInstance*>(*chainer) : nullptr;
        if (!pawn || !ext->core_ || !ext->core_->Entity().IsValid(pawn) ||
            *field_ptr<uint8_t>(pawn, ext->offsets_.base_life_state) != static_cast<uint8_t>(LIFE_ALIVE)) {
            orig(movement_services, move_data);
            return;
        }

        const int32_t slot = ext->ResolveSlotFromPawn(pawn);
        if (slot < 0) {
            orig(movement_services, move_data);
            return;
        }

        const float speed = ext->speed_mods_[static_cast<uint32_t>(slot)];
        if (speed == 1.0f) {
            orig(movement_services, move_data);
            return;
        }

        CGlobalVars* globals = ext->GetGlobals();
        if (!globals) {
            orig(movement_services, move_data);
            return;
        }

        const float saved_frametime = globals->frametime;
        globals->frametime *= speed;
        orig(movement_services, move_data);
        globals->frametime = saved_frametime;
    }

    static bool Detour_AcceptInput(
        CEntityIdentity* ceid,
        CUtlSymbolLarge* input_name,
        CEntityInstance* activator,
        CEntityInstance* caller,
        CVariant* value,
        void* a6,
        void* a7) noexcept
    {
        auto* ext = g_ext.load(std::memory_order_acquire);
        const auto orig = ext ? ext->accept_input_hook_.Original() : nullptr;
        if (!orig)
            return false;

        if (ceid && ceid->m_pInstance && input_name && input_name->String()) {
            const char* input = input_name->String();
            const char c0 = static_cast<char>(input[0] | 0x20);
            if (c0 == 'k' || c0 == 'a' || c0 == 's') {
                const bool is_kv = (c0 == 'k') && V_strnicmp(input, "keyvalue", 8) == 0;
                const bool is_addscore = (c0 == 'a') && V_strnicmp(input, "addscore", 8) == 0;
                const bool is_setmsg = (c0 == 's') && V_stricmp(input, "setmessage") == 0;
                const bool is_setmodel = (c0 == 's') && !is_setmsg && V_stricmp(input, "setmodel") == 0;

                if (is_kv || is_addscore || is_setmsg || is_setmodel) {
                    CEntityInstance* ent = ceid->m_pInstance;
                    if (ext->core_ && ext->core_->Entity().IsValid(ent)) {
                        if (is_kv) {
                            if (is_text_variant(value)) {
                                if (const char* val = variant_to_text(value); val && *val)
                                    return ext->HandleKeyValue(ceid, ent, input, val);
                            }
                            Msg("Invalid value type for input %s\n", input);
                            return false;
                        }
                        if (is_addscore && ext->HandleAddScore(ent, value))
                            return true;
                        if (is_setmsg && ext->HandleSetMessage(ent, value))
                            return true;
                        if (is_setmodel && ext->HandleSetModel(ent, value))
                            return true;
                    }
                }
            }
        }

        return orig(ceid, input_name, activator, caller, value, a6, a7);
    }
};

SW_DEFINE_EXTENSION(CustomIOExtension)
