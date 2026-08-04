local commonlibsf = os.getenv("COMMONLIBSF_PATH")
if not commonlibsf or #commonlibsf == 0 then
    commonlibsf = path.join(os.projectdir(), "..", "commonlibsf")
end

if not os.isdir(commonlibsf) then
    raise("CommonLibSF was not found. Set COMMONLIBSF_PATH or clone it beside this project.")
end

includes(commonlibsf)

set_project("Suit Protocol")
set_version("0.1.14")
set_license("GPL-3.0-or-later")
set_languages("c++23")
set_warnings("allextra")

add_rules("mode.debug", "mode.releasedbg")
add_rules("plugin.vsxmake.autoupdate")
add_requires("nlohmann_json 3.11.3")

target("Suit Protocol")
    add_rules("commonlibsf.plugin", {
        name = "Suit Protocol",
        author = "skunko",
        description = "Transactional animated helmet presentation for Starfield",
        email = ""
    })

    add_packages("nlohmann_json")
    add_files("src/**.cpp")
    add_headerfiles("src/**.h")
    add_includedirs("src")
    set_pcxxheader("src/pch.h")
    add_defines("NOMINMAX", "WIN32_LEAN_AND_MEAN", "_CRT_SECURE_NO_WARNINGS")

    after_build(function(target)
        local modsroot = os.getenv("XSE_SF_MODS_PATH")
        local gameroot = os.getenv("XSE_SF_GAME_PATH")
        local dataroot = nil

        if modsroot and #modsroot > 0 then
            dataroot = path.join(modsroot, target:name())
        elseif gameroot and #gameroot > 0 then
            dataroot = path.join(gameroot, "Data")
        else
            cprint("${yellow}[Suit Protocol] no XSE_SF_MODS_PATH/XSE_SF_GAME_PATH set; skipping deployment")
            return
        end

        -- Copy-only deploys do not remove vanished dist files. Clean retired
        -- bridge and hand-authored scene artifacts explicitly during migration.
        for _, legacy in ipairs({
            "Scripts/SuitProtocol_OSFBridge.pex",
            "Scripts/Source/SuitProtocol_OSFBridge.psc",
            "OSF/SuitProtocol/suitprotocol.osf.json",
            "OSF/SuitProtocol/helmet-hold.osf.json",
            "OSF/SuitProtocol/Animations/helmet_equip.af",
            "OSF/SuitProtocol/Animations/helmet_unequip.af"
        }) do
            os.tryrm(path.join(dataroot, legacy))
        end

        local plugindir = path.join(dataroot, "SFSE", "Plugins")
        os.mkdir(plugindir)
        for _, source in ipairs({ target:targetfile(), target:symbolfile() }) do
            if source and os.isfile(source) then
                os.trycp(source, path.join(plugindir, path.filename(source)))
            end
        end

        -- Deployed copies a user tunes in place. profiles.json is live-reloaded
        -- by the running game, so overwriting it on every build would throw away
        -- the stow transform someone spent a session dialing in.
        local preserved = { ["SFSE/Plugins/SuitProtocol/profiles.json"] = true }

        for _, source in ipairs(os.files(path.join(os.projectdir(), "dist", "**"))) do
            local relative = path.relative(source, path.join(os.projectdir(), "dist"))
            local destination = path.join(dataroot, relative)
            if preserved[relative:gsub("\\", "/")] and os.isfile(destination) then
                cprint("${dim}[Suit Protocol] keeping edited %s", relative)
            else
                os.mkdir(path.directory(destination))
                os.trycp(source, destination)
            end
        end
    end)

target("suit-protocol-test")
    set_kind("binary")
    set_default(false)
    set_languages("c++23")
    add_packages("nlohmann_json")
    add_files("src/Core/Protocol.cpp", "src/Core/HelmetProfiles.cpp",
              "src/Core/OverlayRouteFlow.cpp",
              "src/Core/EnvironmentEvidenceTracker.cpp",
              "src/Core/PlayerActivityTracker.cpp",
              "src/Core/ShipBoundaryTracker.cpp",
              "src/Core/SettingsBridge.cpp",
              "src/Util/FrameProfiler.cpp",
              "test/ProtocolTests.cpp")
    add_includedirs("src")
