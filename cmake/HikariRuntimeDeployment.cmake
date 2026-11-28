include_guard(GLOBAL)

# D3D12 デバイスを作る実行ファイルに Agility SDK の公開記号を入れ、D3D12Core.dll を実行ファイル横の D3D12/ に置く。
function(hikari_deploy_d3d12_agility_runtime target_name)
    target_sources("${target_name}" PRIVATE $<TARGET_OBJECTS:HIKARI_D3D12AgilityExports>)
    add_custom_command(
        TARGET "${target_name}"
        POST_BUILD
        COMMAND
            "${CMAKE_COMMAND}" -E make_directory
            "$<TARGET_FILE_DIR:${target_name}>/${HIKARI_D3D12_AGILITY_DIRECTORY}"
        COMMAND
            "${CMAKE_COMMAND}" -E copy_if_different
            ${HIKARI_D3D12_AGILITY_RUNTIME}
            "$<TARGET_FILE_DIR:${target_name}>/${HIKARI_D3D12_AGILITY_DIRECTORY}"
        VERBATIM)
endfunction()

function(hikari_configure_runtime_deployment target_name)
    set(options NO_INSTALL)
    set(one_value_arguments OUTPUT_NAME WORKING_DIRECTORY)
    cmake_parse_arguments(
        HIKARI_DEPLOY
        "${options}"
        "${one_value_arguments}"
        ""
        ${ARGN})

    if(NOT HIKARI_DEPLOY_OUTPUT_NAME)
        set(HIKARI_DEPLOY_OUTPUT_NAME "HIKARI_Engine")
    endif()
    if(NOT HIKARI_DEPLOY_WORKING_DIRECTORY)
        set(HIKARI_DEPLOY_WORKING_DIRECTORY "${HIKARI_SOURCE_ROOT}")
    endif()

    string(TOUPPER "${HIKARI_PRODUCT}" hikari_product_upper)
    set_target_properties(
        "${target_name}"
        PROPERTIES
            OUTPUT_NAME "${HIKARI_DEPLOY_OUTPUT_NAME}"
            RUNTIME_OUTPUT_DIRECTORY "${HIKARI_RUNTIME_DIRECTORY}"
            "RUNTIME_OUTPUT_DIRECTORY_${hikari_product_upper}"
                "${HIKARI_RUNTIME_DIRECTORY}"
            PDB_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/symbols"
            "PDB_OUTPUT_DIRECTORY_${hikari_product_upper}"
                "${CMAKE_BINARY_DIR}/symbols"
            VS_DEBUGGER_WORKING_DIRECTORY
                "${HIKARI_DEPLOY_WORKING_DIRECTORY}")

    foreach(runtime_file IN LISTS HIKARI_RUNTIME_DEPENDENCIES)
        add_custom_command(
            TARGET "${target_name}"
            POST_BUILD
            COMMAND
                "${CMAKE_COMMAND}" -E copy_if_different
                "${runtime_file}"
                "$<TARGET_FILE_DIR:${target_name}>"
            VERBATIM)
    endforeach()
    hikari_deploy_d3d12_agility_runtime("${target_name}")
    if(HIKARI_STREAMLINE_FRAME_GENERATION_RUNTIME)
        add_custom_command(
            TARGET "${target_name}"
            POST_BUILD
            COMMAND
                "${CMAKE_COMMAND}" -E make_directory
                "$<TARGET_FILE_DIR:${target_name}>/${HIKARI_STREAMLINE_FRAME_GENERATION_DIRECTORY}"
            COMMAND
                "${CMAKE_COMMAND}" -E copy_if_different
                ${HIKARI_STREAMLINE_FRAME_GENERATION_RUNTIME}
                "$<TARGET_FILE_DIR:${target_name}>/${HIKARI_STREAMLINE_FRAME_GENERATION_DIRECTORY}"
            VERBATIM)
    endif()

    add_custom_command(
        TARGET "${target_name}"
        POST_BUILD
        COMMAND
            "${CMAKE_COMMAND}" -E make_directory
            "$<TARGET_FILE_DIR:${target_name}>/EngineContent/Shaders"
        COMMAND
            "${CMAKE_COMMAND}" -E copy_directory_if_different
            "${HIKARI_SOURCE_ROOT}/HIKARI/EngineContent"
            "$<TARGET_FILE_DIR:${target_name}>/EngineContent"
        COMMAND
            "${CMAKE_COMMAND}" -E copy_directory_if_different
            "${HIKARI_SOURCE_ROOT}/HIKARI/Shaders"
            "$<TARGET_FILE_DIR:${target_name}>/EngineContent/Shaders"
        COMMAND
            "${CMAKE_COMMAND}"
            "-DHIKARI_SHADER_SOURCE=${HIKARI_SOURCE_ROOT}/HIKARI/Shaders"
            "-DHIKARI_SHADER_DEPLOYED=$<TARGET_FILE_DIR:${target_name}>/EngineContent/Shaders"
            -P "${HIKARI_SOURCE_ROOT}/cmake/HikariPruneDeployedShaders.cmake"
        VERBATIM)

    if(HIKARI_PRODUCT STREQUAL "Shipping")
        find_program(
            HIKARI_DEPLOY_POWERSHELL_EXECUTABLE
            NAMES powershell.exe
            REQUIRED)
        add_custom_command(
            TARGET "${target_name}"
            POST_BUILD
            COMMAND
                "${HIKARI_DEPLOY_POWERSHELL_EXECUTABLE}"
                -NoProfile
                -ExecutionPolicy Bypass
                -File
                    "${HIKARI_SOURCE_ROOT}/Tools/ShaderCheck/Compile-HikariShaders.ps1"
                -DxcPath
                    "${HIKARI_DXC_EXECUTABLE}"
            WORKING_DIRECTORY "${HIKARI_SOURCE_ROOT}"
            VERBATIM)
    endif()

    if(NOT HIKARI_DEPLOY_NO_INSTALL)
        install(
            TARGETS "${target_name}"
            RUNTIME DESTINATION "${HIKARI_INSTALL_RUNTIME_PREFIX}.")
        if(HIKARI_RUNTIME_DEPENDENCIES)
            install(
                FILES ${HIKARI_RUNTIME_DEPENDENCIES}
                DESTINATION "${HIKARI_INSTALL_RUNTIME_PREFIX}.")
        endif()
        install(
            FILES ${HIKARI_D3D12_AGILITY_RUNTIME}
            DESTINATION "${HIKARI_INSTALL_RUNTIME_PREFIX}${HIKARI_D3D12_AGILITY_DIRECTORY}")
        if(HIKARI_STREAMLINE_FRAME_GENERATION_RUNTIME)
            install(
                FILES ${HIKARI_STREAMLINE_FRAME_GENERATION_RUNTIME}
                DESTINATION "${HIKARI_INSTALL_RUNTIME_PREFIX}${HIKARI_STREAMLINE_FRAME_GENERATION_DIRECTORY}")
        endif()
        install(
            DIRECTORY
                "${HIKARI_SOURCE_ROOT}/HIKARI/EngineContent/"
            DESTINATION
                "${HIKARI_INSTALL_RUNTIME_PREFIX}EngineContent")
        install(
            DIRECTORY
                "${HIKARI_SOURCE_ROOT}/HIKARI/Shaders"
            DESTINATION
                "${HIKARI_INSTALL_RUNTIME_PREFIX}EngineContent"
            FILES_MATCHING
                PATTERN "*.hlsl"
                PATTERN "*.hlsli"
                PATTERN "*.h"
                PATTERN "BuiltinShaderCatalog.json")
        # 部署（POST_BUILD）と同じく、源から消えた着色器を入れた先からも消す。
        string(CONCAT hikari_shader_install_prune_code
            "execute_process(\n"
            "  COMMAND \"${CMAKE_COMMAND}\"\n"
            "    \"-DHIKARI_SHADER_SOURCE=${HIKARI_SOURCE_ROOT}/HIKARI/Shaders\"\n"
            "    \"-DHIKARI_SHADER_DEPLOYED=\$ENV{DESTDIR}\${CMAKE_INSTALL_PREFIX}/${HIKARI_INSTALL_RUNTIME_PREFIX}EngineContent/Shaders\"\n"
            "    -P \"${HIKARI_SOURCE_ROOT}/cmake/HikariPruneDeployedShaders.cmake\"\n"
            "  RESULT_VARIABLE _hikari_shader_prune_result)\n"
            "if(NOT _hikari_shader_prune_result EQUAL 0)\n"
            "  message(FATAL_ERROR \"Pruning stale installed shaders failed.\")\n"
            "endif()")
        install(CODE "${hikari_shader_install_prune_code}")
        string(CONCAT hikari_shader_install_validation_code
            "execute_process(\n"
            "  COMMAND \"${CMAKE_COMMAND}\"\n"
            "    \"-DHIKARI_SHADER_SOURCE_ROOT=${HIKARI_SOURCE_ROOT}/HIKARI/Shaders\"\n"
            "    \"-DHIKARI_SHADER_COOKED_ROOT=${HIKARI_RUNTIME_DIRECTORY}/EngineContent/Shaders/Cooked\"\n"
            "    -P \"${HIKARI_SOURCE_ROOT}/cmake/ValidateBuiltinShaderInstall.cmake\"\n"
            "  RESULT_VARIABLE _hikari_shader_validation_result)\n"
            "if(NOT _hikari_shader_validation_result EQUAL 0)\n"
            "  message(FATAL_ERROR \"Built-in HSHADERC install validation failed.\")\n"
            "endif()")
        install(CODE "${hikari_shader_install_validation_code}")
        string(CONCAT hikari_shader_install_cleanup_code
            "file(REMOVE_RECURSE\n"
            "  \"\$ENV{DESTDIR}\${CMAKE_INSTALL_PREFIX}/${HIKARI_INSTALL_RUNTIME_PREFIX}EngineContent/Shaders/Cooked\")")
        install(CODE "${hikari_shader_install_cleanup_code}")
        install(
            DIRECTORY
                "${HIKARI_RUNTIME_DIRECTORY}/EngineContent/Shaders/Cooked/"
            DESTINATION
                "${HIKARI_INSTALL_RUNTIME_PREFIX}EngineContent/Shaders/Cooked")
    endif()
endfunction()
