includes("lib/commonlibsf")

set_project("Suit Protocol")
set_version("1.3.1")
set_license("GPL-3.0-or-later")
set_languages("c++23")
set_warnings("allextra")

add_rules("mode.debug", "mode.releasedbg")
add_rules("plugin.vsxmake.autoupdate")
add_requires("nlohmann_json 3.11.3")

if os.isfile("../OSF HotPatch/xmake/hotpatch.lua") then
    includes("../OSF HotPatch/xmake/hotpatch.lua")
else
    option("hotpatch")
        set_default(false)
        set_showmenu(true)
        set_description("Enable dev-only /FUNCTIONPADMIN:16 hot-patchable prologue padding (never ship)")
    option_end()
    rule("osf.hotpatch")
        on_config(function (target)
            if has_config("hotpatch") then
                target:set("values", "osf.hotpatch", true)
                target:add("defines", "OSF_HOTPATCH=1")
                target:add("shflags", "/FUNCTIONPADMIN:16", "/OPT:NOREF", "/OPT:NOICF", "/DEBUG:FULL", "/INCREMENTAL:NO", { force = true })
            end
        end)
    rule_end()
end

option("dev_telemetry")
    set_default(false)
    set_description("F10/F11 pose and helmet mesh CSV capture (opt-in, development only; never ship)")
    add_defines("SUIT_PROTOCOL_DEV_TELEMETRY=1")
option_end()

option("profiling")
    set_default(false)
    set_description("Development-only profiler build (see docs/PROFILING.md)")
    add_defines("SUIT_PROTOCOL_PROFILING=1")
option_end()

target("Suit Protocol")
    add_rules("commonlibsf.plugin", {
        name = "Suit Protocol",
        author = "skunko",
        description = "Transactional animated helmet presentation for Starfield"
    })
    add_rules("osf.hotpatch")
    -- Building never touches the live mod; suit-protocol-deploy does.
    set_values("commonlib.plugin.install", false)

    add_syslinks("user32", "d3d11", "dxgi", "windowsapp", "runtimeobject")
    add_options("dev_telemetry", "profiling")
    add_packages("nlohmann_json")
    add_files("src/**.cpp")
    if not has_config("profiling") then
        remove_files("src/Profiling/**.cpp", "src/Util/FrameProfiler.cpp")
    end
    add_headerfiles("src/**.h")
    add_includedirs("src")
    set_pcxxheader("src/pch.h")
    add_defines("NOMINMAX", "WIN32_LEAN_AND_MEAN")
    before_build(function(target)
        os.execv("python", { "-B", path.join(os.projectdir(), "tools", "build-fit-menu.py"), target:targetdir() })
    end)
    add_installfiles("$(builddir)/$(plat)/$(arch)/$(mode)/SuitProtocolHelmetFitMenu.swf",
        "$(builddir)/$(plat)/$(arch)/$(mode)/SuitProtocolHelmetFitMenu_LRG.swf", { prefixdir = "Interface" })
    add_installfiles("dist/(**)")

-- Installs the DLL, PDB and dist/** to XSE_SF_MODS_PATH/Suit Protocol (or XSE_SF_GAME_PATH/Data).
target("suit-protocol-deploy")
    set_kind("phony")
    set_default(false)
    add_deps("Suit Protocol")
    on_build(function(target)
        if has_config("profiling") then
            raise("Refusing to deploy a profiling build; use tools/profiling/Build-ProfilingOverride.ps1.")
        end
        if not os.getenv("XSE_SF_MODS_PATH") and not os.getenv("XSE_SF_GAME_PATH") then
            raise("Set XSE_SF_MODS_PATH or XSE_SF_GAME_PATH before deploying.")
        end
        import("core.project.task").run("install", { target = "Suit Protocol" })
    end)
target_end()

includes("test")
