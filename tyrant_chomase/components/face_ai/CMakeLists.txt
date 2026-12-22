idf_component_register(
    SRCS
        "face_ai.cpp"
    INCLUDE_DIRS
        "include"
    REQUIRES
        esp-dl
        human_face_detect
        spiffs
        esp_timer
)

idf_build_get_property(component_targets __COMPONENT_TARGETS)
if ("___idf_espressif__esp-dl" IN_LIST component_targets)
    idf_component_get_property(espdl_dir espressif__esp-dl COMPONENT_DIR)
elseif("___idf_esp-dl" IN_LIST component_targets)
    idf_component_get_property(espdl_dir esp-dl COMPONENT_DIR)
endif()
set(cmake_dir "${espdl_dir}/fbs_loader/cmake")
include("${cmake_dir}/utilities.cmake")

# Embed face.espdl with strict 16-byte alignment in Flash .rodata for ESP32-S3 PIE 128-bit SIMD
target_add_aligned_binary_data(${COMPONENT_LIB} "${COMPONENT_DIR}/models/face.espdl" BINARY)
