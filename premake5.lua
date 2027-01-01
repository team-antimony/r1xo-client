-- r1-mod build script: `generate.bat` writes build\r1-mod.sln (Visual Studio 2022); `build.bat` also compiles it.

newoption {
	trigger = "dll-prefix",
	value = "PREFIX",
	description = "Prefix for the DLL name (e.g. dev1_ while r1xo.dll is loaded in the game)"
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
		local dirty = false
		if id and id:match("^%x+$") then
			local changes = os.outputof('git -C "' .. root .. '" status --porcelain --untracked-files=no 2>nul')
			dirty = changes ~= nil and #changes > 0
			if dirty then
				id = id .. "-dirty"
			end
			git_line = '#define R1_GIT "' .. id .. '"\n'
		end
		-- SemVer (src/common/version.h): a clean vMAJOR.MINOR.PATCH tag or an
		-- explicit R1_RELEASE=1 build is a release; every other build is the
		-- public testing branch (branch name holds "ptb") or dev.
		local branch = os.outputof('git -C "' .. root .. '" rev-parse --abbrev-ref HEAD 2>nul') or ""
		branch = branch:gsub("%s+$", "")
		local tag = os.outputof('git -C "' .. root .. '" describe --exact-match --tags HEAD 2>nul') or ""
		tag = tag:gsub("%s+$", "")
		local explicit = os.getenv("R1_RELEASE")
		local explicitRelease = explicit ~= nil and explicit ~= "" and explicit ~= "0"
		-- An explicit release build is authoritative even when unrelated files are
		-- dirty; CI and local release packaging set it. A bare clean tag is the other path.
		local release = explicitRelease or (not dirty and tag:match("^v%d+%.%d+%.%d+$") ~= nil)
		local channel = branch:match("ptb") and "ptb" or "dev"
		-- Non-wire identity for Steam presence/lobby data and launcher logs: release,
		-- beta (the public testing branch, still "-ptb.N" in R1_VERSION for the wire)
		-- and dev are distinct strings. R1_VERSION / the connect userinfo are unchanged.
		local build_channel = release and "release" or (channel == "ptb" and "beta" or "dev")
		local numfile = root .. "/build/build_num.txt"
		local n = tonumber((io.readfile(numfile) or ""):match("%d+")) or 0
		n = n + 1
		os.mkdir(root .. "/build")
		io.writefile(numfile, tostring(n))
		local stamp_h = git_line
			.. '#define R1_BUILD_NUM "' .. n .. '"\n'
			.. '#define R1_BUILD_CHANNEL "' .. build_channel .. '"\n'
			.. '#define R1_STAMP "' .. os.date("%a %b %d %Y %I:%M:%S%p") .. '"\n'
		if release then
			stamp_h = stamp_h .. '#define R1_RELEASE 1\n'
		else
			stamp_h = stamp_h .. '#define R1_CHANNEL "' .. channel .. '"\n'
		end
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
		linktimeoptimization "On"
		rtti "Off"
		buildoptions { "/Gw" }
		defines { "NDEBUG" }

	filter { "configurations:Release", "kind:not StaticLib" }
		linkoptions { "/OPT:REF", "/OPT:ICF" }

	filter {}

-- Dear ImGui 1.92.7 (MIT), vendored in deps\imgui with the DX9 and Win32 backends
project "imgui"
	kind "StaticLib"
	language "C++"
	exceptionhandling "Off"
	floatingpoint "Fast"
	files { "deps/imgui/*.cpp", "deps/imgui/*.h" }
	includedirs { "deps/imgui" }

-- r1xo.dll: injected into codoMP_client_shipRetail_loosefs_v2.exe by the launcher
project "client"
	kind "SharedLib"
	language "C++"
	targetname((_OPTIONS["dll-prefix"] or "") .. "r1xo")
	files { "src/client/**.c", "src/client/**.cpp", "src/client/**.h", "src/client/**.rc", "src/common/**.h", "src/common/*.c" }
	includedirs { "src/client", "src/common", "deps/imgui", "build" }
	links { "imgui", "ws2_32", "user32", "version", "winhttp", "bcrypt", "winmm" }
	-- private\ is a separate repository (git-ignored, never exported); built in when it is there
	if os.isdir("private/src") then
		files { "private/src/**.c", "private/src/**.h" }
		defines { "R1_PRIVATE" }
	end
	-- GSC mods for cx_mod (src\client\component\mod.c) go next to the DLL.
	-- Production (Release) ships only r1dbg; Debug keeps experimental/dev mods alongside it.
	filter "configurations:Release"
		postbuildcommands {
			'{COPYDIR} "%{wks.location}/../mods/r1dbg" "%{cfg.targetdir}/mods/r1dbg"',
		}
	filter "configurations:Debug"
		postbuildcommands {
			'{COPYDIR} "%{wks.location}/../mods" "%{cfg.targetdir}/mods"',
		}
	filter {}

-- r1xo.exe: starts the backend and the game, installs the guard DLLs that load r1xo.dll in-process. A console program on purpose:
-- from a terminal it launches as before; double-clicked (its own console) it frees the console and opens gui.c
project "launcher"
	kind "ConsoleApp"
	language "C"
	targetname "r1xo"
	files { "src/launcher/**.c", "src/launcher/**.h", "src/launcher/**.rc", "src/common/**.h", "src/common/*.c" }
	includedirs { "src/common", "build" }
	links { "ws2_32", "version", "comctl32" }
	-- the DLL and the exe share a target name and folder; keep their debug databases apart
	symbolspath "%{cfg.targetdir}/r1xo-launcher.pdb"
	postbuildcommands {
		'{COPYDIR} "%{wks.location}/../assets/launcher" "%{cfg.targetdir}/skins"',
	}

-- r1-iips.dll: loaded into the 3.19 client (and by it into IIPSHostApp.exe) so 3.19 runs without admin rights
project "iips"
	kind "SharedLib"
	language "C"
	targetname "r1-iips"
	files { "src/iips/**.c" }
	includedirs { "src/common", "build" }
	links { "advapi32" }

-- r1-version.dll: installed as <game>\version.dll and <game>\IIPS\version.dll; forwards all VERSION.dll
-- exports to the system module and loads r1-iips.dll + r1xo.dll into the game / IIPSHostApp before entry
project "versionproxy"
	kind "SharedLib"
	language "C"
	targetname "r1-version"
	files { "src/versionproxy/**.c", "src/versionproxy/**.def" }
	includedirs { "src/common" }
