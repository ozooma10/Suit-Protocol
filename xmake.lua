local commonlibsf = os.getenv("COMMONLIBSF_PATH")
local deploy_modsroot = os.getenv("XSE_SF_MODS_PATH")
local deploy_gameroot = os.getenv("XSE_SF_GAME_PATH")

if not commonlibsf or #commonlibsf == 0 then
    commonlibsf = path.join(os.projectdir(), "..", "commonlibsf")
end

if not os.isdir(commonlibsf) and not os.getenv("COMMONLIBSF_PATH") then
    commonlibsf = path.join(os.projectdir(), "..", "..", "commonlibsf")
end

if not os.isdir(commonlibsf) then
    raise("CommonLibSF was not found. Set COMMONLIBSF_PATH or clone it beside this project.")
end

includes(commonlibsf)

set_project("Suit Protocol")
set_version("0.2.0")
set_license("GPL-3.0-or-later")
set_languages("c++23")
set_warnings("allextra")

add_rules("mode.debug", "mode.releasedbg")
add_rules("plugin.vsxmake.autoupdate")
add_requires("nlohmann_json 3.11.3")

option("dev_telemetry")
    set_default(true)
    set_showmenu(true)
    set_description("Enable F10/F11 rendered bone & helmet mesh CSV telemetry capture (disable for release packaging)")
option_end()

option("profiling")
    set_default(false)
    set_showmenu(true)
    set_description("Build development-only multi-threaded profiler override (never ship or deploy to normal mod)")
option_end()

target("Suit Protocol")
    add_rules("commonlibsf.plugin", {
        name = "Suit Protocol",
        author = "skunko",
        description = "Transactional animated helmet presentation for Starfield"
    })
    -- Deploying is the explicit suit-protocol-deploy target, never a side
    -- effect of building whenever ambient XSE paths exist.
    set_values("commonlib.plugin.install", false)

    add_options("dev_telemetry", "profiling")
    add_packages("nlohmann_json")
    add_files("src/**.cpp")
    add_headerfiles("src/**.h")
    add_includedirs("src")
    set_pcxxheader("src/pch.h")
    add_defines("NOMINMAX", "WIN32_LEAN_AND_MEAN", "_CRT_SECURE_NO_WARNINGS")
    if has_config("dev_telemetry") then
        add_defines("SUIT_PROTOCOL_DEV_TELEMETRY=1")
    else
        add_defines("SUIT_PROTOCOL_DEV_TELEMETRY=0")
    end
    if has_config("profiling") then
        add_defines("SUIT_PROTOCOL_PROFILING=1")
    else
        add_defines("SUIT_PROTOCOL_PROFILING=0")
        remove_files("src/Profiling/**.cpp")
    end


target("suit-protocol-deploy")
    set_kind("phony")
    set_default(false)
    add_deps("Suit Protocol")
    on_build(function(target)
        if has_config("profiling") then
            raise("Refusing to deploy a profiling build to the normal mod. Use tools/profiling/Build-ProfilingOverride.ps1 instead.")
        end
        -- File mutations require the build callback sandbox, not project scope.
        local function copy(source, destination)
            os.mkdir(path.directory(destination))
            os.cp(source, destination)
        end

        local function deploy_suit_protocol(plugin)
            local dataroot = nil

            if deploy_modsroot and #deploy_modsroot > 0 then
                dataroot = path.join(deploy_modsroot, plugin:name())
            elseif deploy_gameroot and #deploy_gameroot > 0 then
                dataroot = path.join(deploy_gameroot, "Data")
            else
                raise("set XSE_SF_MODS_PATH or XSE_SF_GAME_PATH before running the deploy target")
            end

            local plugindir = path.join(dataroot, "SFSE", "Plugins")
            for _, source in ipairs({ plugin:targetfile(), plugin:symbolfile() }) do
                if source and os.isfile(source) then
                    copy(source, path.join(plugindir, path.filename(source)))
                end
            end

            -- No user-editable file ships, so every dist file is copied. A
            -- user's own profiles.json is never in dist and is left untouched.
            local distroot = path.join(os.projectdir(), "dist")
            for _, source in ipairs(os.files(path.join(distroot, "**"))) do
                copy(source, path.join(dataroot, path.relative(source, distroot)))
            end
            -- Clean obsolete pre-staged 1P placeholder files from earlier deploys.
            for _, obsolete in ipairs({
                "SuitProtocolFirstPerson.esm",
                path.join("Scripts", "SPFirstPersonRemoval.pex"),
                path.join("Scripts", "Source", "SPFirstPersonRemoval.psc"),
                path.join("SFSE", "Plugins", "SuitProtocol", "first-person-on.spg"),
                path.join("SFSE", "Plugins", "SuitProtocol", "first-person-off.spg"),
                path.join("meshes", "actors", "human", "_1stperson", "animations", "suitprotocol"),
                path.join("meshes", "AnimObjects", "SuitProtocol"),
                path.join("Geometries", "33468bbc0f10be9d1e5e"),
                path.join("Geometries", "50007efc15291cdbdfa1"),
                path.join("Geometries", "6ff4e6daf67b0416760b"),
                path.join("Geometries", "96dcfaa835acf6d9aff1"),
                path.join("Geometries", "a1e55c221c7573163eb8"),
                path.join("Geometries", "0ba7d170e0826bd2f507"),
                path.join("Geometries", "2ba0179c621c7e9c6ecb"),
                path.join("Geometries", "b73bbb1652cb778576db"),
                path.join("Geometries", "cb8e271e10ef0eafb987"),
                path.join("Geometries", "e5b3e7128f7773da80ef"),
                path.join("Meshes", "SuitProtocol", "collar_vapor_puff.nif"),
                path.join("Geometries", "8f41f960389c00bc561e"),
                path.join("Geometries", "c721dc47c7d08b3f8d38"),
                path.join("Geometries", "01fd02c4dbc136a7bdde"),
                path.join("Geometries", "25b2ee43ec88d3df6ed2"),
                path.join("Geometries", "2bfdc3cf660fbeb5fee0"),
                path.join("Geometries", "39e7d54e67b42be08531"),
                path.join("Geometries", "7de7e86f300d5ccd35f0")
            }) do
                local target_path = path.join(dataroot, obsolete)
                if os.exists(target_path) then
                    os.rm(target_path)
                end
            end
            cprint("${green}[Suit Protocol] deployed to %s", dataroot)
        end
        deploy_suit_protocol(target:dep("Suit Protocol"))
    end)

target("suit-protocol-test")
    set_rundir(os.projectdir())
    set_kind("binary")
    set_default(false)
    set_languages("c++23")
    add_packages("nlohmann_json")
    add_files("src/Core/*.cpp",
              "src/Util/FrameProfiler.cpp",
              "src/Util/SceneGraphRead.cpp",
              "test/ProtocolTests.cpp")
    add_includedirs("src")
    add_defines("NOMINMAX", "WIN32_LEAN_AND_MEAN")

target("suit-protocol-fit-check")
    set_kind("binary")
    set_default(false)
    set_rundir(os.projectdir())
    add_packages("nlohmann_json")
    add_files("src/Core/HelmetFitCatalog.cpp", "src/Core/HelmetModelFits.cpp", "test/HelmetFitCatalogCheck.cpp")
    add_includedirs("src")
    add_defines("NOMINMAX", "WIN32_LEAN_AND_MEAN")

target("suit-protocol-bench")
    set_kind("binary")
    set_default(false)
    set_rundir(os.projectdir())
    set_languages("c++23")
    add_packages("nlohmann_json")
    add_files("src/Core/*.cpp", "src/Util/FrameProfiler.cpp", "test/PerformanceBench.cpp")
    add_includedirs("src")
    add_defines("NOMINMAX", "WIN32_LEAN_AND_MEAN")

target("suit-protocol-profiler-test")
    set_kind("binary")
    set_default(false)
    set_rundir(os.projectdir())
    set_languages("c++23")
    add_packages("nlohmann_json")
    add_files("src/Profiling/Profiler.cpp", "src/Profiling/AllocationHooks.cpp", { defines = { "SUIT_PROTOCOL_PROFILING=1" } })
    add_files("test/ProfilerTests.cpp", { defines = { "SUIT_PROTOCOL_PROFILING=1" } })
    add_files("test/ProfilerNoopTest.cpp", { defines = { "SUIT_PROTOCOL_PROFILING=0" } })
    add_includedirs("src")
    add_defines("NOMINMAX", "WIN32_LEAN_AND_MEAN")

target("suit-protocol-grip-check")
    set_kind("binary")
    set_default(false)
    set_rundir(os.projectdir())
    add_packages("nlohmann_json")
    add_files("src/Core/GripMotion.cpp", "src/Core/ProceduralPoseJuice.cpp", "src/Core/CarriedAlignment.cpp",
              "src/Core/HelmetModelFits.cpp", "src/Core/StarfieldNif.cpp", "src/Core/HelmetBoundsGrip.cpp",
              "src/Core/RuntimeHelmetFit.cpp", "test/GripMotionCheck.cpp")
    add_includedirs("src")
