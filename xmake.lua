-- include subprojects
includes("lib/commonlibsf")

-- set project constants
set_project("LocalizedTextRestorer")
set_version("0.2.0")
set_license("MIT")
set_languages("c++23")
set_warnings("allextra")
set_encodings("utf-8")

-- add common rules
add_rules("mode.debug", "mode.releasedbg")

-- third-party packages
add_requires("zlib v1.3.1")

-- define targets
target("LocalizedTextRestorer")
    add_rules("commonlibsf.plugin", {
        name = "LocalizedTextRestorer",
        author = "LocalizedTextRestorer contributors",
        description = "Restores the game's own localized strings that non-localized plugins override with unchanged English text"
    })

    add_packages("zlib")

    -- add src files
    add_files("src/**.cpp")
    add_headerfiles("src/**.h")
    add_includedirs("src")
    set_pcxxheader("src/pch.h")
