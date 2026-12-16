-- Offline native tests, run from the repository root with `xmake test`.
local function native_test(name, ...)
    target(name)
        set_kind("binary")
        set_default(false)
        set_rundir(os.projectdir())
        add_packages("nlohmann_json")
        add_includedirs("../src")
        add_defines("NOMINMAX", "WIN32_LEAN_AND_MEAN")
        add_files(...)
end

local data = "dist/SFSE/Plugins/SuitProtocol/"

native_test("suit-protocol-test", "ProtocolTests.cpp", "../src/Core/*.cpp",
    "../src/Util/FrameProfiler.cpp", "../src/Util/SceneGraphRead.cpp")
    add_defines("SUIT_PROTOCOL_FRAME_PROFILER=1")
    add_tests("protocol")

native_test("suit-protocol-menu-test", "FitMenuTests.cpp", "../src/Integration/FitInput.cpp",
    "../src/Integration/ThumbnailCapture.cpp")
    add_syslinks("user32", "d3d11", "dxgi", "windowsapp", "runtimeobject")
    add_tests("helmet-fit-menu")

native_test("suit-protocol-fit-check", "HelmetFitCatalogCheck.cpp",
    "../src/Core/HelmetFitCatalog.cpp", "../src/Core/HelmetModelFits.cpp")
    add_tests("catalog", { runargs = data .. "HelmetFits/60-vanilla-reviewed.json" })

native_test("suit-protocol-grip-check", "GripMotionCheck.cpp",
    "../src/Core/GripMotion.cpp", "../src/Core/ProceduralPoseJuice.cpp", "../src/Core/CarriedAlignment.cpp",
    "../src/Core/HelmetModelFits.cpp", "../src/Core/StarfieldNif.cpp", "../src/Core/HelmetBoundsGrip.cpp",
    "../src/Core/RuntimeHelmetFit.cpp")
    add_tests("third-person", { runargs = "authoring/grip-library.json" })
    add_tests("first-person", { runargs = { "authoring/grip-library.json", "--first-person" } })

native_test("suit-protocol-profiler-test")
    add_files("ProfilerTests.cpp", "../src/Profiling/Profiler.cpp", "../src/Profiling/AllocationHooks.cpp",
        { defines = "SUIT_PROTOCOL_PROFILING=1" })
    add_files("ProfilerNoopTest.cpp", { defines = "SUIT_PROTOCOL_PROFILING=0" })
    add_tests("profiler")

-- Timing gates, kept out of `xmake test` because parallel tests would skew them.
native_test("suit-protocol-bench", "PerformanceBench.cpp", "../src/Core/*.cpp", "../src/Util/FrameProfiler.cpp")
    add_defines("SUIT_PROTOCOL_FRAME_PROFILER=1")

-- Offline authoring tool. Requires a local copy of the base game's mesh archives.
native_test("suit-protocol-hip-survey", "../authoring/HipSurvey.cpp", "../src/Core/HipFits.cpp",
    "../src/Core/BeltTether.cpp", "../src/Core/HelmetFitCatalog.cpp", "../src/Core/HelmetModelFits.cpp",
    "../src/Core/StarfieldNif.cpp", "../src/Core/HelmetBoundsGrip.cpp", "../src/Core/RuntimeHelmetFit.cpp")
    add_defines("SUIT_PROTOCOL_HIP_SURVEY=1")
target_end()
