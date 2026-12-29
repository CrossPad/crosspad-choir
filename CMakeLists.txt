# Choir -- ESP-IDF component.
#
# Built into the kits its crosspad-app.json names: its own (it starts straight
# into the app) and synth (a home screen). In any other kit it is a component with no sources, so the
# full firmware carries no Choir code -- every kB of an image is a kB of
# PSRAM (it is copied there at boot). The requirements stay the same either
# way: ESP-IDF reads them in an early pass that does not know the kit.
#
# The engine runs once per audio block on the render thread: ChoirEngine.cpp is
# built -O2 over the image's -Os, as the mixer and the USB audio path are.

set(_choir_srcs "")
set(_choir_kit "full")
if(DEFINED CROSSPAD_FW_KIT)
    set(_choir_kit "${CROSSPAD_FW_KIT}")
endif()
file(READ "${CMAKE_CURRENT_LIST_DIR}/crosspad-app.json" _choir_app_json)
string(JSON _choir_kit_count LENGTH "${_choir_app_json}" kits)
math(EXPR _choir_last "${_choir_kit_count} - 1")
foreach(_i RANGE ${_choir_last})
    string(JSON _k GET "${_choir_app_json}" kits ${_i})
    if(_k STREQUAL _choir_kit)
        file(GLOB _choir_srcs "${CMAKE_CURRENT_LIST_DIR}/src/*.cpp")
    endif()
endforeach()

idf_component_register(
    SRCS ${_choir_srcs}
    INCLUDE_DIRS "src"
    REQUIRES
        crosspad-core
        crosspad-gui
        lvgl
)

if(_choir_srcs)
    set_source_files_properties("${CMAKE_CURRENT_LIST_DIR}/src/ChoirEngine.cpp" PROPERTIES
        COMPILE_OPTIONS "-O2;-fno-math-errno;-fno-trapping-math;-freciprocal-math;-fno-signed-zeros")
    if(_choir_kit STREQUAL "choir")
        # Its own kit starts into it: there is no home screen to go back to.
        target_compile_definitions(${COMPONENT_LIB} PRIVATE CHOIR_ONLY_APP=1)
    endif()
    # WHOLE_ARCHIVE keeps the REGISTER_APP-generated _register_Choir_app()
    # alive through linking -- main calls it via AppRegistry_InitAll().
    set_property(TARGET ${COMPONENT_LIB} PROPERTY WHOLE_ARCHIVE ON)
endif()
