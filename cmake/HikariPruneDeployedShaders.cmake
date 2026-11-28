# 部署した着色器の原文のうち、源（HIKARI/Shaders）から消えたものを部署先からも消す。
# copy_directory_if_different は足すだけで消さないので、源で消した・移した头の古い写しが bin に残り、
# 引擎の着色器が古い路径を include したままでも編訳が通ってしまう（公开着色层へ移した头で特に危ない）。
# 内置着色器の烹饪の出力（Cooked/）は源に無いが部署先の正規の中身なので残す。
#   cmake -DHIKARI_SHADER_SOURCE=<HIKARI/Shaders> -DHIKARI_SHADER_DEPLOYED=<EngineContent/Shaders> -P <this>
if(NOT IS_DIRECTORY "${HIKARI_SHADER_SOURCE}" OR NOT IS_DIRECTORY "${HIKARI_SHADER_DEPLOYED}")
    message(FATAL_ERROR "HikariPruneDeployedShaders: source or deployed shader directory is missing")
endif()

file(GLOB_RECURSE _deployed_files LIST_DIRECTORIES false RELATIVE "${HIKARI_SHADER_DEPLOYED}"
    "${HIKARI_SHADER_DEPLOYED}/*")
set(_removed 0)
foreach(_file IN LISTS _deployed_files)
    if(_file MATCHES "^Cooked/")
        continue()
    endif()
    if(NOT EXISTS "${HIKARI_SHADER_SOURCE}/${_file}")
        file(REMOVE "${HIKARI_SHADER_DEPLOYED}/${_file}")
        math(EXPR _removed "${_removed} + 1")
    endif()
endforeach()

# 空になった目录も消す（深い所から）。
file(GLOB_RECURSE _deployed_dirs LIST_DIRECTORIES true RELATIVE "${HIKARI_SHADER_DEPLOYED}"
    "${HIKARI_SHADER_DEPLOYED}/*")
list(SORT _deployed_dirs ORDER DESCENDING)
foreach(_dir IN LISTS _deployed_dirs)
    set(_path "${HIKARI_SHADER_DEPLOYED}/${_dir}")
    if(IS_DIRECTORY "${_path}" AND NOT _dir MATCHES "^Cooked(/|$)")
        file(GLOB _children "${_path}/*")
        if(NOT _children)
            file(REMOVE_RECURSE "${_path}")
        endif()
    endif()
endforeach()

if(_removed GREATER 0)
    message(STATUS "HIKARI: removed ${_removed} deployed shader file(s) no longer in HIKARI/Shaders")
endif()
