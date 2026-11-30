project "EppoScreenshot"
    if _ACTION == "ninja" then
        location ".."
    end

    kind "ConsoleApp"
    language "C++"
    cppdialect "C++20"
    architecture "x86_64"
    staticruntime "Off"
    warnings "Default"
    objdir ("%{wks.location}/build/intermediate/" .. OutputDir .. "/%{prj.name}")
    targetdir ("%{wks.location}/build/bin/" .. OutputDir .. "/%{prj.name}")

    defines {
        "GLM_FORCE_DEPTH_ZERO_TO_ONE",
        -- Default directory holding Resources/ (the engine shader sources); --engine-dir overrides it.
        'EP_SCREENSHOT_ENGINE_DIR="' .. EppoRoot .. '/EppoEditor"',
    }

    files {
        "Source/**.cpp",
        "Source/**.h",
    }

    includedirs {
        "Source",
        Dependencies.IncludeDirectories.Engine,
        Dependencies.IncludeDirectories.Vcpkg,
        Dependencies.IncludeDirectories.Tracy,
        Dependencies.IncludeDirectories.Vulkan,
    }

    links "EppoEngine"
    debugdir "%{cfg.targetdir}"

    filter "configurations:Debug"
        defines { "EP_DEBUG", "TRACY_ENABLE", "TRACY_ON_DEMAND" }
        runtime "Debug"
        symbols "On"
        libdirs { Dependencies.LibraryDirectories.Debug, Dependencies.LibraryDirectories.DebugTracy, Dependencies.LibraryDirectories.Vulkan }

    filter "configurations:Release"
        defines { "EP_RELEASE", "TRACY_ENABLE", "TRACY_ON_DEMAND" }
        runtime "Release"
        symbols "On"
        optimize "Speed"
        libdirs { Dependencies.LibraryDirectories.Release, Dependencies.LibraryDirectories.Vulkan }

    filter "configurations:Dist"
        defines "EP_DIST"
        runtime "Release"
        symbols "Off"
        optimize "Full"
        libdirs { Dependencies.LibraryDirectories.Release, Dependencies.LibraryDirectories.Vulkan }

    filter "system:windows"
        defines { "EP_PLATFORM_WINDOWS" }
        systemversion "latest"
        buildoptions "/utf-8"

    filter { "action:vs*", "system:windows", "toolset:msc" }
        multiprocessorcompile "On"

    filter { "action:vs*", "system:windows" }
        buildoptions "/FS"
        linkoptions "/ignore:4099"

    filter { "system:windows", "configurations:Debug" }
        links(Dependencies.WindowsDebugLinks)

    filter { "system:windows", "configurations:Release or Dist" }
        links(Dependencies.WindowsReleaseLinks)

    filter "system:linux"
        defines { "EP_PLATFORM_LINUX", "__EMULATE_UUID" }
        pic "On"
        linkgroups "On"

    filter { "system:linux", "configurations:Debug" }
        links(Dependencies.LinuxDebugLinks)
        runpathdirs "%{cfg.targetdir}"
        postbuildcommands {
            string.format('{COPYFILE} "%s" "%s/build/bin/%s/EppoScreenshot"', Dependencies.LinuxRuntimeFiles.Debug[1], EppoRoot, OutputDir),
            string.format('{COPYFILE} "%s" "%s/build/bin/%s/EppoScreenshot"', Dependencies.LinuxRuntimeFiles.Debug[2], EppoRoot, OutputDir),
        }

    filter { "system:linux", "configurations:Release or Dist" }
        links(Dependencies.LinuxReleaseLinks)
        runpathdirs "%{cfg.targetdir}"
        postbuildcommands {
            string.format('{COPYFILE} "%s" "%s/build/bin/%s/EppoScreenshot"', Dependencies.LinuxRuntimeFiles.Release[1], EppoRoot, OutputDir),
            string.format('{COPYFILE} "%s" "%s/build/bin/%s/EppoScreenshot"', Dependencies.LinuxRuntimeFiles.Release[2], EppoRoot, OutputDir),
        }

    filter { "system:windows", "configurations:Debug" }
        postbuildcommands {
            string.format('{COPYFILE} "%s" "%s/build/bin/%s/EppoScreenshot"', Dependencies.VulkanDxcompiler, EppoRoot, OutputDir),
            string.format('{COPYDIR} "%s" "%s/build/bin/%s/EppoScreenshot"', Dependencies.RuntimeDirectories.Debug, EppoRoot, OutputDir),
            string.format('{COPYDIR} "%s" "%s/build/bin/%s/EppoScreenshot"', Dependencies.RuntimeDirectories.DebugTracy, EppoRoot, OutputDir),
        }

    filter { "system:windows", "configurations:Release or Dist" }
        postbuildcommands {
            string.format('{COPYFILE} "%s" "%s/build/bin/%s/EppoScreenshot"', Dependencies.VulkanDxcompiler, EppoRoot, OutputDir),
            string.format('{COPYDIR} "%s" "%s/build/bin/%s/EppoScreenshot"', Dependencies.RuntimeDirectories.Release, EppoRoot, OutputDir),
        }

    filter {}
