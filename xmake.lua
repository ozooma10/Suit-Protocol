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
local project_version = "0.2.0"
local version_major, version_minor, version_patch = project_version:match("^(%d+)%.(%d+)%.(%d+)$")
set_version(project_version)
set_license("GPL-3.0-or-later")
set_languages("c++23")
set_warnings("allextra")

add_rules("mode.debug", "mode.releasedbg")
add_rules("plugin.vsxmake.autoupdate")
add_requires("nlohmann_json 3.11.3")

option("suit_test_hooks")
    set_default(false)
    set_showmenu(true)
option_end()

target("Suit Protocol")
    -- Use the base CommonLib plugin rule for DLL/resource configuration, but
    -- deliberately avoid commonlibsf.plugin: that wrapper installs after every
    -- rebuilt target whenever ambient XSE paths exist.
    add_rules("commonlib.plugin")
    add_deps("commonlibsf")

    on_load(function(target)
        target:data_set("commonlib.plugin.config", {
            name = "Suit Protocol",
            author = "skunko",
            description = "Transactional animated helmet presentation for Starfield",
            contact = ""
        })
    end)

    add_packages("nlohmann_json")
    if has_config("suit_test_hooks") then
        add_defines("SUIT_PROTOCOL_TEST_HOOKS")
    end
    add_files("src/**.cpp")
    add_headerfiles("src/**.h")
    add_includedirs("src")
    set_pcxxheader("src/pch.h")
    add_defines("NOMINMAX", "WIN32_LEAN_AND_MEAN", "_CRT_SECURE_NO_WARNINGS",
                "SUIT_PROTOCOL_VERSION_MAJOR=" .. version_major,
                "SUIT_PROTOCOL_VERSION_MINOR=" .. version_minor,
                "SUIT_PROTOCOL_VERSION_PATCH=" .. version_patch)


target("suit-protocol-deploy")
    set_kind("phony")
    set_default(false)
    add_deps("Suit Protocol")
    on_build(function(target)
        if has_config("suit_test_hooks") then
            raise("test-hook builds belong only in an isolated test profile; configure --suit_test_hooks=n before deployment")
        end
        -- File mutations require the build callback sandbox, not project scope.
        local function verified_copy(source, destination)
            os.mkdir(path.directory(destination))
            os.cp(source, destination)
            if io.readfile(source) ~= io.readfile(destination) then
                raise("deployed file verification failed: %s", destination)
            end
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
                    verified_copy(source, path.join(plugindir, path.filename(source)))
                end
            end

            -- No user-editable file ships, so every dist file is copied. A
            -- user's own profiles.json is never in dist and is left untouched.
            local distroot = path.join(os.projectdir(), "dist")
            for _, source in ipairs(os.files(path.join(distroot, "**"))) do
                verified_copy(source, path.join(dataroot, path.relative(source, distroot)))
            end
            os.vrunv("python", {path.join(os.projectdir(), "packaging", "stage_first_person.py"), dataroot})
            cprint("${green}[Suit Protocol] deployment copied and verified at %s", dataroot)
        end
        deploy_suit_protocol(target:dep("Suit Protocol"))
    end)

target("suit-protocol-test")
    set_rundir(os.projectdir())
    set_kind("binary")
    set_default(false)
    set_languages("c++23")
    add_packages("nlohmann_json")
    if has_config("suit_test_hooks") then
        add_defines("SUIT_PROTOCOL_TEST_HOOKS")
    end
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

target("suit-protocol-grip-check")
    set_kind("binary")
    set_default(false)
    set_rundir(os.projectdir())
    add_packages("nlohmann_json")
    add_files("src/Core/GripMotion.cpp", "src/Core/CarriedAlignment.cpp", "src/Core/HelmetModelFits.cpp",
              "test/GripMotionCheck.cpp")
    add_includedirs("src")
