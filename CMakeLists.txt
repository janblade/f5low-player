cmake_minimum_required(VERSION 3.25)
project(f5low_player LANGUAGES C CXX RC)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
add_compile_options(/utf-8 /permissive- /EHsc)
add_compile_definitions(NOMINMAX WIN32_LEAN_AND_MEAN)

set(FFMPEG ${CMAKE_SOURCE_DIR}/deps/ffmpeg)
if(NOT EXISTS ${FFMPEG}/include/libavcodec/avcodec.h)
  message(FATAL_ERROR "FFmpeg is missing: run python tools/fetch_deps.py")
endif()

# Optical F5Low, copied unchanged from OptiScaler-F5 (tools/sync_motion.py)
add_library(motion STATIC
  third_party/optiscaler/motion/OpticalFlow_Dx12.cpp
  third_party/optiscaler/motion/SceneCut_Dx12.cpp
  third_party/optiscaler/motion/TrustMask_Dx12.cpp)
target_include_directories(motion PUBLIC third_party/optiscaler)
target_link_libraries(motion PUBLIC d3d12 dxgi d3dcompiler dxguid)

add_library(media STATIC src/media/Gpu.cpp src/media/Demuxer.cpp src/media/Decoder.cpp src/media/YuvToRgb.cpp src/media/Jpeg.cpp)
target_include_directories(media PUBLIC src ${FFMPEG}/include)
target_link_directories(media PUBLIC ${FFMPEG}/lib)
target_link_libraries(media PUBLIC avcodec avformat avutil swscale d3d12 dxgi d3dcompiler dxguid)
target_compile_options(media PRIVATE /W4 /external:W0 /external:I${FFMPEG}/include)

add_library(fg STATIC src/fg/Motion.cpp src/fg/TensorMaker.cpp src/fg/FsrMaker.cpp src/fg/SinkMaker.cpp)
target_include_directories(fg PUBLIC src PRIVATE third_party/f5low-fg)
target_link_libraries(fg PUBLIC media motion upscale)
target_compile_options(fg PRIVATE /W4 /external:W0
  /external:I${CMAKE_SOURCE_DIR}/third_party/xess/inc
  /external:I${CMAKE_SOURCE_DIR}/third_party/fidelityfx/api/include
  /external:I${CMAKE_SOURCE_DIR}/third_party/fidelityfx/framegeneration/include)

add_library(nr STATIC src/nr/NeuralRendering.cpp)
target_include_directories(nr PUBLIC src)
target_link_libraries(nr PUBLIC media upscale)
target_compile_options(nr PRIVATE /W4)

add_library(upscale STATIC src/upscale/ComputePass.cpp src/upscale/Resample.cpp src/upscale/Sharpen.cpp src/upscale/AiUpscale.cpp
  src/upscale/RtxVideo.cpp src/upscale/Dlss.cpp)
target_include_directories(upscale PUBLIC src PRIVATE ${CMAKE_BINARY_DIR}/shaders)
# AI upscale's shaders take seconds to compile: done here
find_program(FXC fxc REQUIRED) # of the Windows SDK, on the path of Visual Studio's command prompt
file(MAKE_DIRECTORY ${CMAKE_BINARY_DIR}/shaders)
foreach(pass First Middle Sum Last Together)
  string(TOUPPER ${pass} define)
  set(entry network)
  if(pass STREQUAL Together)
    set(entry together)
  endif()
  set(header ${CMAKE_BINARY_DIR}/shaders/AiUpscale_${define}.h)
  add_custom_command(OUTPUT ${header} DEPENDS src/upscale/AiUpscale.hlsl VERBATIM
    COMMAND ${FXC} /nologo /T cs_5_1 /O3 /E ${entry} /D ${define} /Vn k${pass} /Fh ${header} ${CMAKE_SOURCE_DIR}/src/upscale/AiUpscale.hlsl)
  target_sources(upscale PRIVATE ${header})
endforeach()
target_link_libraries(upscale PUBLIC media d3d11)
target_compile_options(upscale PRIVATE /W4)

add_executable(f5bench src/bench/main.cpp src/bench/nr.cpp src/bench/upscale.cpp src/bench/gpu.cpp src/bench/media.cpp src/bench/info.cpp)
target_link_libraries(f5bench PRIVATE fg nr upscale)
target_compile_options(f5bench PRIVATE /W4)
# What the programs load at run time, beside them: FFmpeg, f5low, FSR, the sharpen shaders and, where they were fetched
# (python tools/fetch_deps.py nr), Neural Rendering's DLLs. A target of its own, so that f5player alone gets them too
set(OUT ${CMAKE_BINARY_DIR})
add_custom_target(runtime
  COMMAND ${CMAKE_COMMAND} -E copy_if_different
    ${FFMPEG}/bin/avcodec-63.dll ${FFMPEG}/bin/avformat-63.dll ${FFMPEG}/bin/avutil-61.dll
    ${FFMPEG}/bin/swscale-10.dll ${FFMPEG}/bin/swresample-7.dll ${OUT}
  COMMAND ${CMAKE_COMMAND} -E copy_directory_if_different ${CMAKE_SOURCE_DIR}/deps/f5low ${OUT}/f5low
  COMMAND ${CMAKE_COMMAND} -E copy_if_different ${CMAKE_SOURCE_DIR}/deps/xell/bin/libxell.dll ${OUT}/f5low
  COMMAND ${CMAKE_COMMAND} -E copy_if_different # next to the program: its loader looks there
    ${CMAKE_SOURCE_DIR}/deps/fidelityfx/signedbin/amd_fidelityfx_loader_dx12.dll
    ${CMAKE_SOURCE_DIR}/deps/fidelityfx/signedbin/amd_fidelityfx_framegeneration_dx12.dll ${OUT}
  COMMAND ${CMAKE_COMMAND} -E copy_directory_if_different ${CMAKE_SOURCE_DIR}/third_party/sharpen ${OUT}/sharpen)
# To try an f5low.dll of your own: put it here, not in git
if(EXISTS ${CMAKE_SOURCE_DIR}/deps/f5low-local)
  message(STATUS "f5low: files of deps/f5low-local in place of the pinned kit's")
  add_custom_command(TARGET runtime POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_directory_if_different ${CMAKE_SOURCE_DIR}/deps/f5low-local ${OUT}/f5low)
endif()
add_dependencies(f5bench runtime)
# Neural Rendering's DLLs (optional). build/nr/{model,port,forwarder}
if(EXISTS ${CMAKE_SOURCE_DIR}/deps/nr/forwarder-src/forwarder/dlssnr_forwarder.cpp)
  # The name is the point: the model only takes calls from a module whose path contains "nvngx.dll"
  add_library(forwarder SHARED deps/nr/forwarder-src/forwarder/dlssnr_forwarder.cpp)
  target_link_libraries(forwarder PRIVATE d3d12)
  set_target_properties(forwarder PROPERTIES OUTPUT_NAME nvngx.dll_dlssnr PREFIX "" RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/nr/forwarder
    ARCHIVE_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/nr/forwarder)
  add_dependencies(runtime forwarder)
  foreach(part model port)
    add_custom_command(TARGET runtime POST_BUILD COMMAND ${CMAKE_COMMAND} -E copy_directory_if_different
      ${CMAKE_SOURCE_DIR}/deps/nr/${part} ${OUT}/nr/${part})
  endforeach()
endif()

# The licences of everything that ships beside the programs or is built into them, in one folder
set(LICENCES ${CMAKE_BINARY_DIR}/licences)
set(SUBS ${CMAKE_SOURCE_DIR}/deps/subs/x64-windows-subs)
add_custom_target(licence_files COMMAND ${CMAKE_COMMAND} -E make_directory ${LICENCES})
function(licence name file)
  add_custom_command(TARGET licence_files POST_BUILD COMMAND ${CMAKE_COMMAND} -E copy_if_different
    ${CMAKE_SOURCE_DIR}/${file} ${LICENCES}/${name}.txt)
endfunction()
licence(F5Low-Player LICENSE)
licence(F5Low deps/f5low/LICENSE)
licence(zstd deps/f5low/zstd_LICENSE.txt)
licence(Intel-XeSS deps/f5low/XeSS_LICENSE.txt)
licence(Intel-XeSS-third-party deps/xell/third-party-programs.txt)
licence(Intel-XeSS-headers third_party/xess/LICENSE.txt)
licence(AMD-FidelityFX deps/fidelityfx/docs/license.md)
licence(AMD-FidelityFX-headers third_party/fidelityfx/LICENSE.txt)
licence(BaBaNeuralSharpen third_party/sharpen/BaBaNeuralSharpen_LICENSE.txt)
licence(ArtCNN third_party/artcnn/LICENSE)
licence(FFmpeg deps/ffmpeg/LICENSE.txt)
licence(Inter deps/fonts/inter/LICENSE.txt)
licence(ChakraPetch deps/fonts/chakra/OFL.txt)
licence(RmlUi deps/rmlui/LICENSE.txt)
licence(FreeType-menu deps/freetype/docs/FTL.TXT)
foreach(part libass freetype fribidi harfbuzz brotli bzip2 libpng zlib) # all but the first three are inside ass-9.dll
  licence(${part} deps/subs/x64-windows-subs/share/${part}/copyright)
endforeach()

# Clock and timeline (src/core, headers only), sound (src/audio) and their tests: ctest --test-dir build
add_library(audio STATIC src/audio/AudioDecoder.cpp src/audio/AudioOutput.cpp src/audio/WasapiDevice.cpp)
target_include_directories(audio PUBLIC src ${FFMPEG}/include)
target_link_directories(audio PUBLIC ${FFMPEG}/lib)
target_link_libraries(audio PUBLIC avcodec avutil swresample ole32 avrt)
target_compile_options(audio PRIVATE /W4 /external:W0 /external:I${FFMPEG}/include)
add_executable(core_test tests/core_test.cpp)
target_include_directories(core_test PRIVATE src)
target_compile_options(core_test PRIVATE /W4)
add_executable(audio_test tests/audio_test.cpp)
target_link_libraries(audio_test PRIVATE audio avformat)
target_compile_options(audio_test PRIVATE /W4 /external:W0 /external:I${FFMPEG}/include)
add_custom_command(TARGET audio_test POST_BUILD COMMAND ${CMAKE_COMMAND} -E copy_if_different
  ${FFMPEG}/bin/avcodec-63.dll ${FFMPEG}/bin/avformat-63.dll ${FFMPEG}/bin/avutil-61.dll ${FFMPEG}/bin/swresample-7.dll
  $<TARGET_FILE_DIR:audio_test>)
enable_testing()
add_test(NAME core COMMAND core_test)
add_test(NAME audio COMMAND audio_test)

# Subtitles (src/subs): libass with FreeType, FriBidi, HarfBuzz, built by vcpkg (deps.lock.json "subs")
if(NOT EXISTS ${SUBS}/include/ass/ass.h)
  message(FATAL_ERROR "libass is missing: set VCPKG_ROOT and run python tools/fetch_deps.py")
endif()
add_library(subs STATIC src/subs/SubtitleDecoder.cpp src/subs/SubtitleRenderer.cpp src/subs/SubtitleFile.cpp
  src/subs/SubtitleOverlay.cpp)
target_include_directories(subs PUBLIC src ${FFMPEG}/include PRIVATE ${SUBS}/include)
target_link_directories(subs PUBLIC ${FFMPEG}/lib)
target_link_libraries(subs PUBLIC media avcodec avformat avutil ${SUBS}/lib/ass.lib)
target_compile_options(subs PRIVATE /W4 /external:W0 /external:I${FFMPEG}/include /external:I${SUBS}/include)
# Imports of a program with subtitles come from its own folder or System32 only
target_link_options(subs INTERFACE /DEPENDENTLOADFLAG:0xA00)
# The DLLs, next to the programs
function(copy_subs target)
  add_custom_command(TARGET ${target} POST_BUILD COMMAND ${CMAKE_COMMAND} -E copy_if_different
    ${SUBS}/bin/ass-9.dll ${SUBS}/bin/fribidi-0.dll ${FFMPEG}/bin/avcodec-63.dll ${FFMPEG}/bin/avformat-63.dll
    ${FFMPEG}/bin/avutil-61.dll ${FFMPEG}/bin/swresample-7.dll $<TARGET_FILE_DIR:${target}>)
endfunction()
add_executable(subs_test tests/subs_test.cpp)
target_link_libraries(subs_test PRIVATE subs)
target_compile_options(subs_test PRIVATE /W4 /external:W0 /external:I${FFMPEG}/include)
copy_subs(subs_test)
add_test(NAME subs COMMAND subs_test)

# The player's controls: RmlUi (MIT) with FreeType, both built from the pinned sources; src/ui, ui/
block()
  set(BUILD_SHARED_LIBS OFF)
  set(CMAKE_POLICY_VERSION_MINIMUM 3.5)
  foreach(part ZLIB BZIP2 PNG HARFBUZZ BROTLI)
    set(FT_DISABLE_${part} ON)
  endforeach()
  add_subdirectory(deps/freetype ${CMAKE_BINARY_DIR}/freetype EXCLUDE_FROM_ALL)
  add_library(Freetype::Freetype ALIAS freetype)
  set(RMLUI_PRECOMPILED_HEADERS ON)
  add_subdirectory(deps/rmlui ${CMAKE_BINARY_DIR}/rmlui EXCLUDE_FROM_ALL)
endblock()

add_library(ui STATIC src/ui/Ui.cpp src/ui/RenderDx12.cpp src/ui/Art.cpp src/ui/Figure.cpp)
target_include_directories(ui PUBLIC src)
target_link_libraries(ui PUBLIC media d3d12 d3dcompiler PRIVATE RmlUi::Core)
target_compile_options(ui PRIVATE /W4 /external:W0 /external:I${CMAKE_SOURCE_DIR}/deps/rmlui/Include)

add_executable(ui_test tests/ui_test.cpp)
target_link_libraries(ui_test PRIVATE ui windowscodecs ole32)
target_compile_options(ui_test PRIVATE /W4)
# the ui folder beside the programs: style, document and fonts. A target of its own, so that a change of only the style
# sheet is copied too
set(UI_OUT ${CMAKE_BINARY_DIR}/ui)
add_custom_target(ui_files ALL
  COMMAND ${CMAKE_COMMAND} -E copy_directory_if_different ${CMAKE_SOURCE_DIR}/ui ${UI_OUT}
  COMMAND ${CMAKE_COMMAND} -E make_directory ${UI_OUT}/fonts
  COMMAND ${CMAKE_COMMAND} -E copy_if_different
    ${CMAKE_SOURCE_DIR}/deps/fonts/inter/extras/ttf/Inter-Regular.ttf ${CMAKE_SOURCE_DIR}/deps/fonts/inter/extras/ttf/Inter-Medium.ttf
    ${CMAKE_SOURCE_DIR}/deps/fonts/inter/extras/ttf/Inter-SemiBold.ttf ${CMAKE_SOURCE_DIR}/deps/fonts/chakra/fonts/ChakraPetch-Medium.ttf
    ${CMAKE_SOURCE_DIR}/deps/fonts/chakra/fonts/ChakraPetch-SemiBold.ttf ${CMAKE_SOURCE_DIR}/deps/fonts/chakra/fonts/ChakraPetch-Bold.ttf
    ${UI_OUT}/fonts)
add_dependencies(ui_test ui_files)

# Playback (src/pipeline): the threads between a file and the window, and its test (tests/pipeline_test.py)
add_library(pipeline STATIC src/pipeline/Player.cpp src/pipeline/Read.cpp src/pipeline/ReadSound.cpp src/pipeline/Video.cpp src/pipeline/Generate.cpp)
target_include_directories(pipeline PUBLIC src)
target_link_libraries(pipeline PUBLIC media fg nr upscale audio dxgi)
target_compile_options(pipeline PRIVATE /W4 /external:W0 /external:I${FFMPEG}/include)
add_executable(pipeline_test tests/pipeline_test.cpp)
target_link_libraries(pipeline_test PRIVATE pipeline youtube winmm psapi)
target_compile_options(pipeline_test PRIVATE /W4 /external:W0 /external:I${FFMPEG}/include)
add_dependencies(pipeline_test f5bench) # the DLLs beside the programs, f5low, sharpen, nr
add_custom_command(TARGET pipeline_test POST_BUILD COMMAND ${CMAKE_COMMAND} -E copy_if_different
  ${FFMPEG}/bin/swresample-7.dll $<TARGET_FILE_DIR:pipeline_test>)

# The sources of videos and what the player asks them (src/player/Source.h)
add_library(sources STATIC src/player/Source.cpp src/player/Sources.cpp src/player/Folders.cpp)
target_include_directories(sources PUBLIC src)
target_link_libraries(sources PUBLIC youtube)
target_compile_options(sources PRIVATE /W4)

# The player: window, presenter and drawing (src/player). f5player links the playback pipeline once there is a target
# "pipeline" (src/pipeline, added above this block); f5player_fake links a stand-in that shows numbered test pictures.
add_library(shell OBJECT src/player/Logic.cpp src/player/History.cpp src/player/Video.cpp src/player/Presenter.cpp src/player/Window.cpp
  src/player/SubtitleFeed.cpp src/player/Links.cpp src/player/Pictures.cpp src/player/Account.cpp src/player/Drop.cpp)
target_link_libraries(shell PUBLIC ui upscale media subs sources dxgi dwmapi shell32 ole32 gdi32 user32 advapi32)
target_compile_options(shell PRIVATE /W4 /external:W0 /external:I${FFMPEG}/include)
target_compile_definitions(shell PRIVATE UNICODE _UNICODE)
function(f5_player name)
  add_executable(${name} WIN32 src/player/player.manifest src/player/f5player.rc ${ARGN})
  target_link_libraries(${name} PRIVATE shell)
  add_dependencies(${name} ui_files licence_files)
  add_custom_command(TARGET ${name} POST_BUILD COMMAND ${CMAKE_COMMAND} -E copy_directory_if_different
    ${CMAKE_SOURCE_DIR}/third_party/sharpen $<TARGET_FILE_DIR:${name}>/sharpen)
  copy_subs(${name})
endfunction()
# the stand-in's add-on and resolver need no internet (tests/player_links.py)
f5_player(f5player_fake tests/fake_player.cpp tests/fake_youtube.cpp)
target_compile_options(f5player_fake PRIVATE /W4)
if(TARGET pipeline)
  f5_player(f5player src/player/LinkBackend.cpp)
  target_link_libraries(f5player PRIVATE pipeline)
  add_dependencies(f5player runtime)
endif()
add_executable(player_test tests/player_test.cpp src/player/Logic.cpp src/player/History.cpp src/player/Links.cpp src/player/Drop.cpp)
target_include_directories(player_test PRIVATE src)
target_link_libraries(player_test PRIVATE sources ole32 shell32)
target_compile_options(player_test PRIVATE /W4)
add_test(NAME player COMMAND player_test)
add_executable(source_test tests/source_test.cpp src/player/Links.cpp src/player/Account.cpp)
target_link_libraries(source_test PRIVATE sources)
target_compile_options(source_test PRIVATE /W4)
add_test(NAME source COMMAND source_test)
add_executable(pictures_test tests/pictures_test.cpp src/player/Pictures.cpp)
target_link_libraries(pictures_test PRIVATE media sources windowscodecs ole32)
target_compile_options(pictures_test PRIVATE /W4)
add_dependencies(pictures_test f5bench) # FFmpeg's DLLs beside the programs
add_test(NAME pictures COMMAND pictures_test)

# YouTube links as an add-on (src/youtube): yt-dlp and Deno fetched on request, links resolved to two streams. No GPU,
# no window. Offline tests: ctest; with the network: youtube_test net <folder> / resolve <folder> <id>
add_library(youtube STATIC src/youtube/Links.cpp src/youtube/Process.cpp src/youtube/Download.cpp src/youtube/AddOn.cpp
  src/youtube/Resolve.cpp src/youtube/List.cpp src/youtube/Json.cpp)
target_include_directories(youtube PUBLIC src)
target_link_libraries(youtube PUBLIC winhttp bcrypt wintrust crypt32 runtimeobject)
target_compile_options(youtube PRIVATE /W4)
# The sign-in at Twitch and the followed live channels (src/twitch); no internet in its test
target_sources(youtube PRIVATE src/twitch/Twitch.cpp)
add_executable(twitch_test tests/twitch_test.cpp src/player/Account.cpp)
target_link_libraries(twitch_test PRIVATE sources)
target_compile_options(twitch_test PRIVATE /W4)
add_test(NAME twitch COMMAND twitch_test)

# The sign-in at Crunchyroll and what is browsed there (src/crunchyroll); no internet in its test
target_sources(youtube PRIVATE src/crunchyroll/Crunchyroll.cpp)
add_executable(crunchyroll_test tests/crunchyroll_test.cpp src/player/Account.cpp)
target_link_libraries(crunchyroll_test PRIVATE sources)
target_compile_options(crunchyroll_test PRIVATE /W4)
add_test(NAME crunchyroll COMMAND crunchyroll_test)
add_executable(youtube_test tests/youtube_test.cpp)
target_link_libraries(youtube_test PRIVATE youtube)
target_compile_options(youtube_test PRIVATE /W4)
add_test(NAME youtube COMMAND youtube_test)
