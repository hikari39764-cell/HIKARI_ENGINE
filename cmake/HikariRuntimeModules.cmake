include_guard(GLOBAL)

# Runtime module card:
# - Owns: compile ownership for one semantic Runtime source domain.
# - Does not own: public SDK shape, serialized data, or cross-domain behavior.
# - Provides: private STATIC targets composed by HIKARI_RuntimeInterface (alias HIKARI::Runtime).
# - Consumes: the existing Runtime include and third-party compile contracts.
# - Allowed callers: HIKARI_RuntimeInterface only.
# - Internal archives are aggregated by the public Runtime target; these are
#   compile/size ownership boundaries, not independently consumable SDKs.
# - Fallback: HIKARI::Runtime remains the only public link target. Its real name is HIKARI_RuntimeInterface so that
#   it differs from the module library hikari_runtime by more than letter case.
#
# Two kinds of module live here:
# - Moved modules (hikari_add_module): HIKARI/<Dir>/Public/<Dir>/ holds the headers other modules may include,
#   HIKARI/<Dir>/Private/<Dir>/ holds the .cpp files and the module-internal headers. Include paths stay
#   "<Dir>/...". A moved module sees only its own Public and Private, the SDK headers, third-party libraries and
#   the modules it DEPENDS on, so an include of a module it does not depend on fails to compile. The headers
#   shared with HLSL (HIKARI/Shaders/Include) have their own include root, hikari_shader_include (CMakeLists.txt).
# - Render3D (with Vfx, which is one layer with it) is laid out the same way but built as two libraries,
#   hikari_runtime_render3d and hikari_runtime_render3d_features: HIKARI/Render3D and HIKARI/Vfx keep their own
#   Public and Private, both libraries see both Private directories, and every other target sees the two Public
#   directories through the INTERFACE target hikari_render3d_public. They do not see the shared HIKARI include root.
# - Assets is a moved module (hikari_assets). Authoring (inspector interfaces, headers only) is the INTERFACE target
#   hikari_authoring, laid out as HIKARI/Authoring/Public/Authoring; Assets links it privately, Scene publicly.
# - Scene is a moved module (hikari_scene): world, components, rendering components, UI, sequencer, camera and
#   navigation are one library. Recast is linked privately by CMakeLists.txt.
# - Physics, Gameplay and Animation are moved modules (hikari_physics, hikari_gameplay, hikari_animation), declared in
#   the direction of their includes: Gameplay includes Physics, Animation includes Gameplay. Jolt is linked privately
#   by CMakeLists.txt.
# - Runtime and Tools are moved modules (hikari_runtime, hikari_tools). Runtime is the composition root: it includes
#   every module below it. Tools holds editor-time tools only (the lighting bake), so Shipping has no Tools module.
# - hikari_runtime_game_project_sdk is the SDK bridge library of Runtime: its sources live in HIKARI/Runtime/Private
#   but build as a library of their own, because the hosts link it whole (cmake/HikariSdk.cmake) so every exported SDK
#   symbol stays in the host. It links only Runtime and the modules below it.
# - There are no modules left that share the old include roots.

set(
    HIKARI_RUNTIME_MODULE_SPECS
    "hikari_runtime_game_project_sdk|HIKARI_RUNTIME_GAME_PROJECT_SDK_SOURCES"
    "hikari_runtime_render3d|HIKARI_RUNTIME_RENDER3D_SOURCES"
    "hikari_runtime_render3d_features|HIKARI_RUNTIME_RENDER3D_FEATURE_SOURCES")

set(HIKARI_RUNTIME_MODULE_SOURCE_VARIABLES)
foreach(module_spec IN LISTS HIKARI_RUNTIME_MODULE_SPECS)
    string(REPLACE "|" ";" module_parts "${module_spec}")
    list(GET module_parts 1 source_variable)
    set(${source_variable})
    list(APPEND HIKARI_RUNTIME_MODULE_SOURCE_VARIABLES "${source_variable}")
endforeach()

# A moved module is found by its directory layout; its key is the directory name in lower case.
set(HIKARI_MODULE_KEYS)
foreach(runtime_source IN LISTS HIKARI_RUNTIME_SOURCES)
    file(
        RELATIVE_PATH
        runtime_relative_path
        "${HIKARI_SOURCE_ROOT}"
        "${runtime_source}")
    string(REPLACE "\\" "/" runtime_relative_path "${runtime_relative_path}")
    # Render3D and Vfx sources are sorted below by their include path (HIKARI/Render3D/Surface/...).
    set(runtime_group_path "${runtime_relative_path}")
    set(runtime_in_render3d FALSE)
    if(runtime_relative_path MATCHES "^HIKARI/(Render3D|Vfx)/(Public|Private)/(.*)$")
        set(runtime_group_path "HIKARI/${CMAKE_MATCH_3}")
        set(runtime_in_render3d TRUE)
    endif()

    if(runtime_source IN_LIST HIKARI_GAME_PROJECT_SDK_EXPORT_SOURCES)
        # The SDK bridge files live in HIKARI/Runtime/Private but build as their own library: the hosts link it
        # whole (cmake/HikariSdk.cmake), so every exported SDK symbol stays in the host.
        list(
            APPEND
            HIKARI_RUNTIME_GAME_PROJECT_SDK_SOURCES
            "${runtime_source}")
    elseif(NOT runtime_in_render3d AND runtime_relative_path MATCHES "^HIKARI/([A-Za-z0-9]+)/(Public|Private)/")
        set(module_directory "${CMAKE_MATCH_1}")
        string(TOLOWER "${module_directory}" module_key)
        set(HIKARI_MODULE_DIRECTORY_${module_key} "${module_directory}")
        list(APPEND HIKARI_MODULE_KEYS "${module_key}")
        list(APPEND HIKARI_MODULE_SOURCES_${module_key} "${runtime_source}")
    elseif(runtime_group_path MATCHES
        "^HIKARI/Render3D/Surface/HIKARI_(SceneSurfaceSet|RenderFrameSurfaceRegistry)\\.cpp$")
        # The surface set and its cross-stage registry are core semantic
        # handoffs. Concrete Surface render targets remain feature-owned.
        list(APPEND HIKARI_RUNTIME_RENDER3D_SOURCES "${runtime_source}")
    elseif(
        runtime_group_path MATCHES
        "^HIKARI/(Vfx|Render3D/(Color|Features|Lighting|Reflection|ScreenSpace|Shadow|Surface|Ui|Vfx|Water))/")
        list(APPEND HIKARI_RUNTIME_RENDER3D_FEATURE_SOURCES "${runtime_source}")
    elseif(runtime_group_path MATCHES "^HIKARI/Render3D/")
        list(APPEND HIKARI_RUNTIME_RENDER3D_SOURCES "${runtime_source}")
    else()
        message(
            FATAL_ERROR
            "Runtime source has no internal module owner: "
            "${runtime_relative_path}")
    endif()
endforeach()
list(REMOVE_DUPLICATES HIKARI_MODULE_KEYS)
foreach(module_key IN LISTS HIKARI_MODULE_KEYS)
    list(APPEND HIKARI_RUNTIME_MODULE_SOURCE_VARIABLES "HIKARI_MODULE_SOURCES_${module_key}")
endforeach()

set(hikari_owned_runtime_sources)
foreach(source_variable IN LISTS HIKARI_RUNTIME_MODULE_SOURCE_VARIABLES)
    if(NOT ${source_variable})
        message(
            FATAL_ERROR
            "Runtime module source set is empty: ${source_variable}")
    endif()
    list(APPEND hikari_owned_runtime_sources ${${source_variable}})
endforeach()
list(LENGTH HIKARI_RUNTIME_SOURCES hikari_runtime_source_count)
list(LENGTH hikari_owned_runtime_sources hikari_owned_runtime_source_count)
set(hikari_unique_runtime_sources ${hikari_owned_runtime_sources})
list(REMOVE_DUPLICATES hikari_unique_runtime_sources)
list(LENGTH hikari_unique_runtime_sources hikari_unique_runtime_source_count)
if(
    NOT hikari_owned_runtime_source_count EQUAL hikari_runtime_source_count OR
    NOT hikari_unique_runtime_source_count EQUAL hikari_runtime_source_count)
    message(
        FATAL_ERROR
        "Internal Runtime module ownership must cover every Runtime source "
        "exactly once.")
endif()

# A module name is the directory name under HIKARI/ in lower case; underscores are ignored, so
# render_contracts is HIKARI/RenderContracts.
function(hikari_module_key name output_variable)
    string(REPLACE "_" "" module_key "${name}")
    string(TOLOWER "${module_key}" module_key)
    set("${output_variable}" "${module_key}" PARENT_SCOPE)
endfunction()

# hikari_add_module(<name> [DEPENDS <lower module>...] [LINKS <target>...] [PRIVATE_LINKS <target>...])
# PUBLIC include directories are the module's Public and the SDK headers (the stable contract below every
# module); Private is a PRIVATE include directory. DEPENDS modules and their Public pass down through
# target_link_libraries. LINKS (PUBLIC) and PRIVATE_LINKS name targets that hikari_add_module did not create, such as
# the INTERFACE targets hikari_render3d_public and hikari_authoring. Third-party and system libraries are linked by
# the caller.
function(hikari_add_module name)
    cmake_parse_arguments(PARSE_ARGV 1 module "" "" "DEPENDS;LINKS;PRIVATE_LINKS")
    hikari_module_key("${name}" module_key)
    if(NOT HIKARI_MODULE_SOURCES_${module_key})
        message(
            FATAL_ERROR
            "Module '${name}' has no sources under HIKARI/<Dir>/Public or HIKARI/<Dir>/Private.")
    endif()
    set(target_name "hikari_${module_key}")
    set(module_directory "${HIKARI_SOURCE_ROOT}/HIKARI/${HIKARI_MODULE_DIRECTORY_${module_key}}")
    add_library("${target_name}" STATIC ${HIKARI_MODULE_SOURCES_${module_key}})
    target_include_directories(
        "${target_name}"
        PUBLIC
            "${module_directory}/Public"
            "${HIKARI_SOURCE_ROOT}/include"
        PRIVATE
            "${module_directory}/Private")
    foreach(dependency IN LISTS module_DEPENDS)
        hikari_module_key("${dependency}" dependency_key)
        # Only an already defined module can be a dependency, so the module graph cannot contain a cycle.
        if(NOT TARGET "hikari_${dependency_key}")
            message(
                FATAL_ERROR
                "Module '${name}' depends on '${dependency}', which is not defined before it.")
        endif()
        target_link_libraries("${target_name}" PUBLIC "hikari_${dependency_key}")
    endforeach()
    foreach(link_target IN LISTS module_LINKS)
        if(NOT TARGET "${link_target}")
            message(
                FATAL_ERROR
                "Module '${name}' links '${link_target}', which is not defined before it.")
        endif()
        target_link_libraries("${target_name}" PUBLIC "${link_target}")
    endforeach()
    foreach(link_target IN LISTS module_PRIVATE_LINKS)
        if(NOT TARGET "${link_target}")
            message(
                FATAL_ERROR
                "Module '${name}' links '${link_target}', which is not defined before it.")
        endif()
        target_link_libraries("${target_name}" PRIVATE "${link_target}")
    endforeach()
    hikari_configure_engine_target("${target_name}")
    set_target_properties(
        "${target_name}"
        PROPERTIES
            FOLDER "Engine/Runtime/Internal")
    source_group(
        TREE "${HIKARI_SOURCE_ROOT}"
        FILES
            ${HIKARI_MODULE_SOURCES_${module_key}})
    set_property(GLOBAL APPEND PROPERTY HIKARI_MODULE_TARGETS "${target_name}")
endfunction()

# hikari_add_runtime_module(<target> <source variable> PRIVATE_OF <module directory>... MODULES <target>...)
# A library that is not a module of its own: its sources live in the Private of the listed module directories
# (HIKARI/<Dir>/Private), which it sees, and it links exactly the MODULES given, so it sees only their Public.
function(
    hikari_add_runtime_module
    target_name
    source_variable)
    cmake_parse_arguments(PARSE_ARGV 2 module "" "" "PRIVATE_OF;MODULES")
    add_library("${target_name}" STATIC)
    target_sources(
        "${target_name}"
        PRIVATE
            ${${source_variable}})
    target_include_directories(
        "${target_name}"
        PRIVATE
            "${HIKARI_SOURCE_ROOT}/include")
    foreach(module_directory IN LISTS module_PRIVATE_OF)
        target_include_directories(
            "${target_name}"
            PRIVATE
                "${HIKARI_SOURCE_ROOT}/HIKARI/${module_directory}/Private")
    endforeach()
    target_link_libraries(
        "${target_name}"
        PRIVATE
            ${module_MODULES}
            ${HIKARI_RUNTIME_BUILD_DEPENDENCIES})
    hikari_configure_engine_target("${target_name}")
    set_target_properties(
        "${target_name}"
        PROPERTIES
            FOLDER "Engine/Runtime/Internal")
    source_group(
        TREE "${HIKARI_SOURCE_ROOT}"
        FILES
            ${${source_variable}})
endfunction()

function(hikari_define_runtime_modules output_variable)

    # Moved modules, lowest first: a DEPENDS module must be listed before the module that uses it.
    hikari_add_module(core)
    hikari_add_module(diagnostics DEPENDS core)
    hikari_add_module(platform DEPENDS core)
    hikari_add_module(input DEPENDS core platform)
    hikari_add_module(audio DEPENDS core)
    hikari_add_module(project DEPENDS core)
    hikari_add_module(gfx DEPENDS core diagnostics project)
    hikari_add_module(render_contracts DEPENDS core gfx)
    hikari_add_module(render_core DEPENDS core diagnostics gfx render_contracts)
    hikari_add_module(render2d DEPENDS core gfx input render_contracts render_core)
    # Render3D and Vfx headers other modules may include; the libraries themselves are the groups below.
    add_library(hikari_render3d_public INTERFACE)
    target_include_directories(
        hikari_render3d_public
        INTERFACE
            "${HIKARI_SOURCE_ROOT}/HIKARI/Render3D/Public"
            "${HIKARI_SOURCE_ROOT}/HIKARI/Vfx/Public")
    target_link_libraries(
        hikari_render3d_public
        INTERFACE
            hikari_core
            hikari_diagnostics
            hikari_gfx
            hikari_input
            hikari_rendercontracts
            hikari_rendercore
            hikari_render2d)
    set_property(GLOBAL APPEND PROPERTY HIKARI_MODULE_TARGETS hikari_render3d_public)
    # The modules at or below Render3D: the two Render3D libraries link only these, so they cannot see Assets.
    get_property(render3d_modules GLOBAL PROPERTY HIKARI_MODULE_TARGETS)
    # Authoring (inspector interfaces) is headers only, so it is an INTERFACE target, not a module with sources.
    add_library(hikari_authoring INTERFACE)
    target_include_directories(
        hikari_authoring
        INTERFACE
            "${HIKARI_SOURCE_ROOT}/HIKARI/Authoring/Public")
    target_link_libraries(
        hikari_authoring
        INTERFACE
            hikari_core
            hikari_rendercontracts)
    set_property(GLOBAL APPEND PROPERTY HIKARI_MODULE_TARGETS hikari_authoring)
    # Assets includes Render3D and Vfx headers (hikari_render3d_public) and, in three .cpp files, Authoring.
    hikari_add_module(
        assets
        DEPENDS core project gfx render_contracts
        LINKS hikari_render3d_public
        PRIVATE_LINKS hikari_authoring)
    # Scene includes Render3D and Vfx headers (hikari_render3d_public) and, in seven Public headers, Authoring.
    hikari_add_module(
        scene
        DEPENDS core diagnostics gfx input audio project render_contracts render_core assets
        LINKS hikari_render3d_public hikari_authoring)
    # Physics includes Scene, Assets and RenderContracts headers, Authoring in one Public header and, in one .cpp file,
    # Render3D.
    hikari_add_module(
        physics
        DEPENDS core render_contracts assets scene
        LINKS hikari_authoring
        PRIVATE_LINKS hikari_render3d_public)
    # Gameplay includes Physics in one Public header, Input, Scene, Assets and RenderContracts headers, Authoring in two
    # Public headers and, in two .cpp files, Render3D.
    hikari_add_module(
        gameplay
        DEPENDS core input render_contracts assets scene physics
        LINKS hikari_authoring
        PRIVATE_LINKS hikari_render3d_public)
    # Animation includes Gameplay in two .cpp files, Scene, Assets and RenderContracts headers, and Authoring in one
    # .cpp file.
    hikari_add_module(
        animation
        DEPENDS core render_contracts assets scene gameplay
        PRIVATE_LINKS hikari_authoring)
    # Runtime is the composition root: it includes every module below it. Its Public headers include Core, Input,
    # Project, RenderContracts, Assets, Scene, Render3D and Vfx headers.
    hikari_add_module(
        runtime
        DEPENDS
            core diagnostics platform input audio project gfx render_contracts render_core render2d assets scene
            physics gameplay animation
        LINKS hikari_render3d_public)
    # The modules at or below Runtime: the SDK bridge library links only these, so it cannot see Tools.
    get_property(runtime_modules GLOBAL PROPERTY HIKARI_MODULE_TARGETS)
    # HIKARI/Tools holds editor-time tools only (lighting bake): Shipping has no sources for it.
    if(HIKARI_MODULE_SOURCES_tools)
        hikari_add_module(
            tools
            DEPENDS core project gfx render_contracts render_core assets scene runtime
            LINKS hikari_render3d_public)
    endif()
    foreach(module_key IN LISTS HIKARI_MODULE_KEYS)
        if(NOT TARGET "hikari_${module_key}")
            message(
                FATAL_ERROR
                "HIKARI/${HIKARI_MODULE_DIRECTORY_${module_key}} is laid out as Public/Private "
                "but is not declared with hikari_add_module.")
        endif()
    endforeach()

    get_property(runtime_targets GLOBAL PROPERTY HIKARI_MODULE_TARGETS)
    foreach(module_spec IN LISTS HIKARI_RUNTIME_MODULE_SPECS)
        string(REPLACE "|" ";" module_parts "${module_spec}")
        list(GET module_parts 0 module_target)
        list(GET module_parts 1 module_sources)
        if(module_target MATCHES "^hikari_runtime_render3d")
            set(module_options PRIVATE_OF Render3D Vfx MODULES ${render3d_modules})
        else()
            set(module_options PRIVATE_OF Runtime MODULES ${runtime_modules})
        endif()
        hikari_add_runtime_module(
            "${module_target}"
            "${module_sources}"
            ${module_options})
        list(APPEND runtime_targets "${module_target}")
    endforeach()
    set("${output_variable}" "${runtime_targets}" PARENT_SCOPE)
endfunction()
