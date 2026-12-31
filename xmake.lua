set_project("cs2_customio")
set_languages("cxx23")
add_rules("mode.debug", "mode.release")

local sw2_dir = path.join(os.scriptdir(), "third_party/swiftlys2-extension-sdk")
local s2sdk_dir = path.join(sw2_dir, "vendor/s2sdk")

local s2sdk_includes = {
    path.join(s2sdk_dir, "public"),
    path.join(s2sdk_dir, "public/tier0"),
    path.join(s2sdk_dir, "public/tier1"),
    path.join(s2sdk_dir, "public/mathlib"),
    path.join(s2sdk_dir, "public/entity2"),
    path.join(s2sdk_dir, "game/shared"),
    path.join(s2sdk_dir, "common"),
}

target("cs2_customio")
    set_kind("shared")
    set_filename("cs2_customio" .. (is_plat("windows") and ".dll" or ".so"))
    add_files("src/extension.cpp")
    add_includedirs(
        "src",
        "src/compat",
        path.join(sw2_dir, "c/include"),
        path.join(sw2_dir, "cpp/include")
    )
    add_sysincludedirs(table.unpack(s2sdk_includes))
    add_defines("USE_AM_S2SDK=1", "X64BITS", "PLATFORM_64BITS")
    if is_plat("windows") then
        add_defines("COMPILER_MSVC", "COMPILER_MSVC64", "WIN32", "WIN64", "_ITERATOR_DEBUG_LEVEL=0", "NOMINMAX")
        add_linkdirs(path.join(s2sdk_dir, "lib/public/win64"))
        add_links("tier0")
        add_cxflags("/W4", "/WX", "/utf-8", "/Zi", "/FS", {force = true})
        add_shflags("/DEBUG", {force = true})
        if is_mode("release") then
            add_cxflags("/O2", {force = true})
        end
    else
        add_defines(
            "COMPILER_GCC", "_LINUX", "LINUX", "POSIX", "GNUC", "_GLIBCXX_USE_CXX11_ABI=0",
            "_finite=finite", "stricmp=strcasecmp", "_stricmp=strcasecmp",
            "strnicmp=strncasecmp", "_strnicmp=strncasecmp", "strcmpi=strcasecmp",
            "_vsnprintf=vsnprintf", "_alloca=alloca"
        )
        add_linkdirs(path.join(s2sdk_dir, "lib/linux64"))
        add_links("tier0")
        add_cxflags("-Wall", "-Wextra", "-Werror", "-fvisibility=hidden", "-fvisibility-inlines-hidden", {force = true})
        add_shflags(
            "-static-libstdc++",
            "-Wl,--exclude-libs,ALL",
            "-Wl,-z,defs",
            "-Wl,--version-script=" .. path.join(os.scriptdir(), "exports.map"),
            {force = true}
        )
        if is_mode("release") then
            add_cxflags("-O3", {force = true})
        end
    end
target_end()
