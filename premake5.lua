-- r1-mod build script: `generate.bat` writes build\r1-mod.sln (Visual Studio 2022); `build.bat` also compiles it.

newoption {
	trigger = "dll-prefix",
	value = "PREFIX",
	description = "Prefix for the DLL name (e.g. dev1_ while r1-mod.dll is loaded in the game)"
}

workspace "r1-mod"
	location "build"
	configurations { "Debug", "Release" }
	platforms { "Win32" }
	startproject "launcher"

	architecture "x86"
	staticruntime "On"
	characterset "MBCS"
	warnings "Default"
	defines { "_CRT_SECURE_NO_WARNINGS" }

	-- R1_GIT: the commit this build comes from, "-dirty" with uncommitted changes (src/common/version.h).
	-- build.bat runs premake before every build, so it stays current.
	do
		local root = _MAIN_SCRIPT_DIR
		local id = os.outputof('git -C "' .. root .. '" rev-parse --short HEAD 2>nul')
		local git_line = ""
		if id and id:match("^%x+$") then
			local dirty = os.outputof('git -C "' .. root .. '" status --porcelain --untracked-files=no 2>nul')
			if dirty and #dirty > 0 then
				id = id .. "-dirty"
			end
			git_line = '#define R1_GIT "' .. id .. '"\n'
		end
		local numfile = root .. "/build/build_num.txt"
		local n = tonumber((io.readfile(numfile) or ""):match("%d+")) or 0
		n = n + 1
		os.mkdir(root .. "/build")
		io.writefile(numfile, tostring(n))
		local stamp_h = git_line
			.. '#define R1_BUILD_NUM "' .. n .. '"\n'
			.. '#define R1_STAMP "' .. os.date("%a %b %d %Y %I:%M:%S%p") .. '"\n'
		io.writefile(root .. "/build/r1_stamp.h", stamp_h)
	end

	targetdir "build/bin/%{cfg.platform}/%{cfg.buildcfg}"
	objdir "build/obj/%{prj.name}/%{cfg.platform}/%{cfg.buildcfg}"

	filter "configurations:Debug"
		symbols "On"
		optimize "Off"
		defines { "DEBUG" }

	filter "configurations:Release"
		symbols "On"
		optimize "Speed"
		defines { "NDEBUG" }

	filter {}

-- Dear ImGui 1.92.7 (MIT), vendored in deps\imgui with the DX9 and Win32 backends
project "imgui"
	kind "StaticLib"
	language "C++"
	files { "deps/imgui/*.cpp", "deps/imgui/*.h" }
	includedirs { "deps/imgui" }

-- r1-mod.dll: injected into codoMP_client_shipRetail_loosefs_v2.exe by the launcher
project "client"
	kind "SharedLib"
	language "C++"
	targetname((_OPTIONS["dll-prefix"] or "") .. "r1-mod")
	files { "src/client/**.c", "src/client/**.cpp", "src/client/**.h", "src/common/**.h" }
	includedirs { "src/client", "src/common", "deps/imgui", "build" }
	links { "imgui", "ws2_32", "user32", "version" }
	-- private\ is a separate repository (git-ignored, never exported); built in when it is there
	if os.isdir("private/src") then
		files { "private/src/**.c", "private/src/**.h" }
		defines { "R1_PRIVATE" }
	end
	-- GSC mods for cx_mod (src\client\component\mod.c) go next to the DLL
	-- azza and codol_prodiigy_v1 build on r1dbg through their mod.ini (requires=r1dbg): cx_mod layers them on the server
	-- and nothing is copied between folders. mods\codjumper still carries its own copy of r1dbg (below)
	postbuildcommands {
		'{COPYDIR} "%{wks.location}/../mods" "%{cfg.targetdir}/mods"',
		-- mods\codjumper does the same
		'{COPYDIR} "%{wks.location}/../mods/r1dbg/maps" "%{cfg.targetdir}/mods/codjumper/maps"',
		'{COPYFILE} "%{wks.location}/../mods/codjumper/maps/mp/gametypes/_r1_main.gsc" "%{cfg.targetdir}/mods/codjumper/maps/mp/gametypes/_r1_main.gsc"',
	}

-- r1-mod.exe: starts the backend and the game, injects r1-mod.dll at the entry point. A console program on purpose:
-- from a terminal it launches as before; double-clicked (its own console) it frees the console and opens gui.c
project "launcher"
	kind "ConsoleApp"
	language "C"
	targetname "r1-mod"
	files { "src/launcher/**.c", "src/launcher/**.h", "src/launcher/**.rc", "src/common/**.h" }
	includedirs { "src/common", "build" }
	links { "ws2_32" }
	-- the DLL and the exe share a target name and folder; keep their debug databases apart
	symbolspath "%{cfg.targetdir}/r1-mod-launcher.pdb"
	postbuildcommands {
		'{COPYDIR} "%{wks.location}/../assets/launcher" "%{cfg.targetdir}/skins"',
	}

-- r1-iips.dll: loaded into the 3.19 client (and by it into IIPSHostApp.exe) so 3.19 runs without admin rights
project "iips"
	kind "SharedLib"
	language "C"
	targetname "r1-iips"
	files { "src/iips/**.c", "src/common/inject.h" }
	includedirs { "src/common", "build" }
	links { "advapi32" }
