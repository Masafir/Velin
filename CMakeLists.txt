cmake_minimum_required(VERSION 3.24)
project(Velin VERSION 1.1.0 LANGUAGES CXX RC)
if(NOT WIN32 OR NOT MSVC)
  message(FATAL_ERROR "Windows et MSVC sont requis")
endif()
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
configure_file(src/resources/velin.rc.in generated/velin.rc @ONLY)

set(DEFS UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN _WIN32_WINNT=0x0A00
  WINRT_NO_SOURCE_LOCATION) # sinon le chemin du dossier de compilation finit dans l'exe
set(OPTS $<$<COMPILE_LANGUAGE:CXX>:/W4;/permissive-;/EHsc;/utf-8;/bigobj>
  $<$<AND:$<COMPILE_LANGUAGE:CXX>,$<CONFIG:Release>>:/O2;/GL>)

add_library(velin_core STATIC
  src/core/util.cpp
  src/core/json.cpp
  src/core/flate.cpp
  src/core/xml.cpp
  src/core/zip.cpp
  src/core/image.cpp
  src/core/epub.cpp
  src/core/cbz.cpp
  src/core/pdf.cpp
  src/core/pdftext.cpp
  src/core/pdfbook.cpp
  src/core/reflow.cpp
  src/core/compose.cpp
  src/core/booktext.cpp
  src/core/pdfwrite.cpp
  src/core/typeset.cpp
  src/core/formats.cpp
  src/core/library.cpp
  src/core/export.cpp
  src/core/server.cpp
  src/core/qr.cpp
)
target_compile_features(velin_core PUBLIC cxx_std_20)
target_include_directories(velin_core PUBLIC src)
target_compile_definitions(velin_core PUBLIC ${DEFS})
target_compile_options(velin_core PRIVATE ${OPTS})
target_link_libraries(velin_core PUBLIC windowscodecs ole32 oleaut32 shell32 shlwapi user32 advapi32 shcore windowsapp
  ws2_32 iphlpapi dwrite)

add_executable(Velin WIN32
  src/main.cpp
  src/ui/render.cpp
  src/ui/actions.cpp
  src/ui/window.cpp
  src/ui/update.cpp
  "${CMAKE_CURRENT_BINARY_DIR}/generated/velin.rc"
  app.manifest
)
target_compile_options(Velin PRIVATE ${OPTS})
target_compile_definitions(Velin PRIVATE VELIN_VERSION=L"${PROJECT_VERSION}")
target_link_libraries(Velin PRIVATE delayimp velin_core d2d1 dwrite gdi32 dwmapi comctl32 comdlg32 uxtheme)
target_link_options(Velin PRIVATE $<$<CONFIG:Release>:/LTCG> /MANIFEST:EMBED
  /MANIFESTINPUT:${CMAKE_CURRENT_SOURCE_DIR}/app.manifest /DELAYLOAD:winhttp.dll /DELAYLOAD:bcrypt.dll)

# Tests en console ; aussi « VelinTests convertir livre.pdf dossier » pour essayer un PDF.
add_executable(VelinTests tests/tests.cpp)
target_compile_options(VelinTests PRIVATE ${OPTS})
target_link_libraries(VelinTests PRIVATE velin_core)
target_link_options(VelinTests PRIVATE $<$<CONFIG:Release>:/LTCG>)
