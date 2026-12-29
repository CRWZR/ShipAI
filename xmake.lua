includes("lib/commonlibsf")

set_project("ShipAI")
set_version("0.1.0")
set_license("GPL-3.0")
set_languages("c++23")
set_warnings("allextra")
set_encodings("utf-8")

add_rules("mode.debug", "mode.releasedbg")

target("ShipAI")
    add_rules("commonlibsf.plugin", {
        name = "ShipAI",
        author = "Crowzer",
        description = "Ship AI voice prototype"
    })
    add_files("src/**.cpp")
    add_headerfiles("src/**.h")
    add_includedirs("src")
    set_pcxxheader("src/pch.h")
    add_syslinks("winmm")
