add_rules("mode.debug", "mode.release")

add_repositories("levimc-repo https://github.com/LiteLDev/xmake-repo.git")
add_repositories("miracleforest-repo https://github.com/MiracleForest/xmake-repo.git")

add_requires("levilamina 1.3.4", {configs = { target_type = "server" }})
add_requires("poco 1.13.3", {configs = { net = true, shared = false }})
add_requires("levibuildscript 0.4.1")
add_requires("cpr[ssl=y] 1.11.1")

if not has_config("vs_runtime") then
    set_runtimes("MD")
end

target("UniteBan")
    add_rules("@levibuildscript/linkrule")
    add_rules("@levibuildscript/modpacker")
    add_cxflags(
        "/EHa",
        "/utf-8",
        "/W4",
        "/w44265",
        "/w44289",
        "/w44296",
        "/w45263",
        "/w44738",
        "/w45204"
    )
    add_defines(
        "NOMINMAX",
        "UNICODE",
        "_HAS_CXX23=1",
        "UBA_EXPORT"
    )
    add_packages("levilamina", "poco", "cpr")
    set_exceptions("none")
    set_kind("shared")
    set_languages("cxx20")
    set_symbols("debug")
    add_headerfiles("src/**.h")
    add_files("src/**.cpp")
    add_includedirs("src")
    add_defines("POCO_STATIC")
    set_optimize("aggressive")
    after_build(function (target) 
        local target_path = path.join(os.projectdir(), "bin", target:name(), "lang")
        if os.exists(target_path) then
            os.rm(target_path)
        end
        os.cp(path.join(os.projectdir(), "lang"), target_path)
    end)