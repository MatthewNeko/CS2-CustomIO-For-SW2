using System.Runtime.InteropServices;
using Microsoft.Extensions.Logging;
using SwiftlyS2.Shared;
using SwiftlyS2.Shared.Convars;
using SwiftlyS2.Shared.Events;
using SwiftlyS2.Shared.Plugins;

namespace CustomIO;

[PluginMetadata(
    Id = "CS2 CustomIO For SW2",
    Version = "2.0.0",
    Name = "CustomIO SW2",
    Author = "DarkerZ, LynchMus & ZombiEden",
    Description = "Fixes missing CSS/CS:GO keyvalues and custom inputs via native C++23 extension",
    Website = "https://github.com/MatthewNeko/CS2-CustomIO-For-SW2")]
public sealed unsafe class CustomIO(ISwiftlyCore core) : BasePlugin(core)
{
    private const string SharedApiKey = "cs2_customio.api.v1";
    private const uint ExpectedAbiVersion = 1;

    private const string SigSetEntityName = "CEntityInstance::SetEntityName";
    private const string SigSetGravityScale = "CBaseEntity::SetGravityScale";
    private const string SigSetMoveType = "CBaseEntity::SetMoveType";

    [StructLayout(LayoutKind.Sequential)]
    private struct CustomIoApiV1
    {
        public uint AbiVersion;
        public uint StructSize;
        public delegate* unmanaged[Cdecl]<void*, void*, void*, int, int> Configure;
        public delegate* unmanaged[Cdecl]<int, void> SetDebug;
        public delegate* unmanaged[Cdecl]<void> Shutdown;
    }

    private IConVar<bool>? _ioDebug;
    private CustomIoApiV1* _api;
    private string? _nativePath;
    private bool _loadedByUs;

    public override void Load(bool hotReload)
    {
        _ioDebug = Core.ConVar.CreateOrFind("sw_iodebug", "Enable IO Debug", false);

        if (!TryResolveRequiredSignature(SigSetEntityName, out nint setEntityName) ||
            !TryResolveRequiredSignature(SigSetGravityScale, out nint setGravityScale) ||
            !TryResolveRequiredSignature(SigSetMoveType, out nint setMoveType))
        {
            return;
        }

        string libName = OperatingSystem.IsWindows() ? "cs2_customio.dll" : "cs2_customio.so";
        string nativePath = Path.GetFullPath(Path.Combine(Core.PluginPath, "native", libName));

        if (!Core.Extension.HasSharedPointer(SharedApiKey))
        {
            if (!File.Exists(nativePath))
            {
                Core.Logger.LogError("Native extension library not found: {Path}", nativePath);
                return;
            }
            if (!Core.Extension.LoadFromPath(nativePath))
            {
                Core.Logger.LogError("Failed to load native extension: {Path}", nativePath);
                return;
            }
            _loadedByUs = true;
            _nativePath = nativePath;
        }

        if (!TryBindApi(out CustomIoApiV1* api))
        {
            CleanupNative();
            return;
        }

        int rc = api->Configure(
            (void*)setEntityName,
            (void*)setGravityScale,
            (void*)setMoveType,
            _ioDebug.Value ? 1 : 0);
        if (rc != 0)
        {
            Core.Logger.LogError("Native extension configure failed (rc={Code}).", rc);
            CleanupNative();
            return;
        }

        _api = api;
        Core.Event.OnConVarValueChanged += OnConVarValueChanged;
    }

    public override void Unload()
    {
        Core.Event.OnConVarValueChanged -= OnConVarValueChanged;
        CleanupNative();
    }

    private bool TryResolveRequiredSignature(string name, out nint address)
    {
        if (Core.GameData.TryGetSignature(name, out address) && address != 0)
            return true;

        Core.Logger.LogError("Missing or unresolved gamedata signature '{Name}'.", name);
        address = 0;
        return false;
    }

    private bool TryBindApi(out CustomIoApiV1* api)
    {
        api = null;
        if (!Core.Extension.HasSharedPointer(SharedApiKey))
        {
            Core.Logger.LogError("Native extension key '{Key}' is not published.", SharedApiKey);
            return false;
        }

        nint raw = Core.Extension.GetSharedPointer(SharedApiKey);
        if (raw == 0)
        {
            Core.Logger.LogError("Native extension key '{Key}' resolved to null.", SharedApiKey);
            return false;
        }

        var candidate = (CustomIoApiV1*)raw;
        if (candidate->AbiVersion != ExpectedAbiVersion ||
            candidate->StructSize < (uint)sizeof(CustomIoApiV1) ||
            candidate->Configure == null ||
            candidate->SetDebug == null ||
            candidate->Shutdown == null)
        {
            Core.Logger.LogError(
                "Native extension ABI mismatch (got v{Ver}, size={Size}; expected v{ExpVer}, size>={ExpSize}).",
                candidate->AbiVersion, candidate->StructSize, ExpectedAbiVersion, sizeof(CustomIoApiV1));
            return false;
        }

        api = candidate;
        return true;
    }

    private void OnConVarValueChanged(IOnConVarValueChanged e)
    {
        if (!string.Equals(e.ConVarName, "sw_iodebug", StringComparison.OrdinalIgnoreCase))
            return;

        var api = _api;
        if (api is not null && _ioDebug is not null)
            api->SetDebug(_ioDebug.Value ? 1 : 0);
    }

    private void CleanupNative()
    {
        var api = _api;
        _api = null;
        if (api is not null && api->Shutdown != null)
            api->Shutdown();

        if (_loadedByUs && _nativePath is not null)
        {
            string path = _nativePath;
            _loadedByUs = false;
            _nativePath = null;
            Core.Extension.UnloadFromPath(path);
        }
    }
}
