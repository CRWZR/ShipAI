includes("lib/commonlibsf")

set_project("SELEN")
set_version("0.8.0")
set_license("GPL-3.0")
set_languages("c++23")
set_warnings("allextra")
set_encodings("utf-8")

add_rules("mode.debug", "mode.releasedbg")

target("SELEN")
    add_rules("commonlibsf.plugin", {
        name = "SELEN",
        author = "Crowzer",
        description = "Synthetic Evolving Lattice for Experimental Navigation"
    })
    add_files("src/**.cpp")
    add_headerfiles("src/**.h")
    add_includedirs("src")
    add_syslinks("winmm")
