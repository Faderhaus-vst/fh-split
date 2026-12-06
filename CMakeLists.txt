cmake_minimum_required(VERSION 3.22)

# Statische MSVC-Runtime: das Plugin braucht kein extra VC++-Redistributable
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

# Versionsnummer kommt aus der Datei VERSION (wird beim Release hochgezählt)
file(STRINGS "${CMAKE_CURRENT_SOURCE_DIR}/VERSION" APP_VERSION LIMIT_COUNT 1)
string(STRIP "${APP_VERSION}" APP_VERSION)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/VERSION")

project(PbSplit VERSION ${APP_VERSION})

add_subdirectory(libs/JUCE)
include(design/DesignSystem.cmake)
include(kit/PbKit.cmake)

# Was der Messtest braucht (ohne Processor/Editor/Plugin-Formate)
set(SPLIT_DSP Source/SplitDsp.cpp Source/SplitEngine.cpp)

pb_add_plugin(PbSplit
    NAME        "FH Split"
    CODE        Splt
    CATEGORIES  Fx Tools
    SOURCES     ${SPLIT_DSP} Source/PluginCatalog.cpp Source/Plugin.cpp Source/RackStyle.cpp Source/RackEditor.cpp
    DSP_SOURCES ${SPLIT_DSP}
    TEST        Tests/SplitTest.cpp
    STRINGS     Source/Strings.cpp)

# Oberfläche „Effekt-Rack“: eigene Schriften (alle OFL, Lizenzen in Resources/fonts)
juce_add_binary_data(PbSplitRackFonts
    HEADER_NAME RackFonts.h
    NAMESPACE RackFonts
    SOURCES Resources/fonts/BarlowCondensed-SemiBold.ttf
            Resources/fonts/BarlowCondensed-Bold.ttf
            Resources/fonts/Barlow-Medium.ttf
            Resources/fonts/ShareTechMono-Regular.ttf)
set_target_properties(PbSplitRackFonts PROPERTIES POSITION_INDEPENDENT_CODE TRUE)
target_link_libraries(PbSplit PRIVATE PbSplitRackFonts)

#------------------------------------------------------------------------------
# Plugins hosten (nur hier im Plugin, nicht im Kit): VST3 immer, VST2 über FST.
#
# VST2-Hosting (.dll-Plugins): JUCE braucht <pluginterfaces/vst2.x/aeffect(x).h>. Statt des nicht mehr
# erhältlichen Steinberg-SDKs nutzen wir FST (libs/FST, GPLv3, wie Vocal Chain), eingebunden über die
# Weiterleitungs-Header in Source/vst2. Drei Korrekturen an FST als Kopie im Build-Ordner (Submodul bleibt
# unverändert) - dieselben wie in Vocal Chain, sonst stürzen echte VST2-Plugins beim Laden ab:
#  1. MidiKeyName::keyName ohne Größe -> feste Größe 64
#  2. PinProperties zu klein (80 statt 128 Byte) -> 48 Byte Reserve
#  3. SpeakerArrangement::speakers offenes Array -> feste Größe 8
option(PB_SPLIT_VST2 "VST2-Plugins (.dll) hosten (braucht libs/FST)" ON)

set(FST_SOURCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/libs/FST/fst")
if(PB_SPLIT_VST2 AND NOT EXISTS "${FST_SOURCE_DIR}/fst.h")
    message(WARNING "libs/FST fehlt ('git submodule update --init') - FH Split hostet nur VST3.")
    set(PB_SPLIT_VST2 OFF)
endif()

target_compile_definitions(PbSplit PUBLIC JUCE_PLUGINHOST_VST3=1)
target_link_libraries(PbSplit PRIVATE juce::juce_audio_processors)

if(PB_SPLIT_VST2)
    set(FST_PATCHED_DIR "${CMAKE_CURRENT_BINARY_DIR}/fst-patched/fst")
    file(READ "${FST_SOURCE_DIR}/fst.h" FST_HEADER)

    function(fst_patch search replace)
        string(FIND "${FST_HEADER}" "${search}" pos)
        if(pos EQUAL -1)
            message(FATAL_ERROR "FST hat sich geändert: '${search}' nicht gefunden - Patch in CMakeLists.txt prüfen.")
        endif()
        string(REPLACE "${search}" "${replace}" patched "${FST_HEADER}")
        set(FST_HEADER "${patched}" PARENT_SCOPE)
    endfunction()

    fst_patch("char keyName[];" "char keyName[64];")
    fst_patch("char shortLabel[8];" "char shortLabel[8]; char pbSplitReserved[48];")
    fst_patch("t_fstSpeakerProperties speakers[];" "t_fstSpeakerProperties speakers[8];")
    file(WRITE "${FST_PATCHED_DIR}/fst.h" "${FST_HEADER}")
    configure_file("${FST_SOURCE_DIR}/aeffect.h"  "${FST_PATCHED_DIR}/aeffect.h"  COPYONLY)
    configure_file("${FST_SOURCE_DIR}/aeffectx.h" "${FST_PATCHED_DIR}/aeffectx.h" COPYONLY)
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${FST_SOURCE_DIR}/fst.h")

    target_compile_definitions(PbSplit PUBLIC JUCE_PLUGINHOST_VST=1)
    target_include_directories(PbSplit PUBLIC
        "${CMAKE_CURRENT_SOURCE_DIR}/Source/vst2"
        "${CMAKE_CURRENT_BINARY_DIR}/fst-patched")
endif()

# Der Messtest hostet einen eigenen Test-Prozessor (Latenzausgleich, Speichern/Laden)
if(TARGET PbSplitTest)
    target_link_libraries(PbSplitTest PRIVATE juce::juce_audio_processors)
    # Engine-Meldungen kommen aus dem Wörterbuch
    target_sources(PbSplitTest PRIVATE Source/Strings.cpp kit/PbI18n.cpp)
endif()

design_system_add_test()

# Prüfung mit echten, installierten Plugins (nicht im CI): PbSplitHostCheck.exe ["VST2.dll"]
add_executable(PbSplitHostCheck Tests/HostCheck.cpp)
target_link_libraries(PbSplitHostCheck PRIVATE PbSplit)
target_compile_definitions(PbSplitHostCheck PRIVATE $<TARGET_PROPERTY:PbSplit,COMPILE_DEFINITIONS>)
target_include_directories(PbSplitHostCheck PRIVATE $<TARGET_PROPERTY:PbSplit,INCLUDE_DIRECTORIES> ${CMAKE_CURRENT_SOURCE_DIR}/kit)
target_compile_features(PbSplitHostCheck PRIVATE cxx_std_17)
if(MSVC)
    target_compile_options(PbSplitHostCheck PRIVATE /utf-8)
endif()
