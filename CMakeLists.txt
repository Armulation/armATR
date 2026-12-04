cmake_minimum_required(VERSION 3.13)
project(arqATR C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_EXTENSIONS ON)
if(NOT CMAKE_BUILD_TYPE)
	set(CMAKE_BUILD_TYPE Release)
endif()
set(CMAKE_POSITION_INDEPENDENT_CODE ON)
add_compile_options(-Wall -Wextra -Wno-unused-parameter)

# The emulator: what the consoles share, then each console from its own folder. A console's
# sources are every .c file in its folder, so adding a file there needs no change here.
file(GLOB A26_SOURCES CONFIGURE_DEPENDS src/a26/*.c)
file(GLOB A8_SOURCES CONFIGURE_DEPENDS src/a8/*.c)
file(GLOB A78_SOURCES CONFIGURE_DEPENDS src/a78/*.c)
file(GLOB LYNX_SOURCES CONFIGURE_DEPENDS src/lynx/*.c)
file(GLOB COMMON_SOURCES CONFIGURE_DEPENDS src/common/*.c)
add_library(arq_atr STATIC src/atr.c ${COMMON_SOURCES} ${A26_SOURCES} ${A8_SOURCES} ${A78_SOURCES} ${LYNX_SOURCES})
target_include_directories(arq_atr PUBLIC src)
target_link_libraries(arq_atr PUBLIC m)
target_compile_options(arq_atr PRIVATE -O3)

# atrrun, the headless runner the checks use
add_executable(atrrun tools/atrrun.c)
target_link_libraries(atrrun arq_atr)

# The 6502 alone against Tom Harte's SingleStepTests (tests/README.md says where they come from)
add_executable(sst tests/sst.c)
target_include_directories(sst PRIVATE src)
target_compile_options(sst PRIVATE -Wno-unused-function)

# retrorun: any libretro core, headless, for the comparisons with the reference emulators
if(EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/../arqNES/shared/libretro/libretro.h)
	add_executable(retrorun tools/retrorun.c)
	target_link_libraries(retrorun dl)
	target_compile_options(retrorun PRIVATE -Wno-unused-parameter)
endif()

# The libretro core, with the Arqulators pieces it uses (libretro.h, core options) copied into shared/
add_library(arq_atr_libretro SHARED libretro/libretro.c shared/libretro/options.c)
target_include_directories(arq_atr_libretro PRIVATE shared/libretro)
target_link_libraries(arq_atr_libretro arq_atr)
set_target_properties(arq_atr_libretro PROPERTIES PREFIX "" C_VISIBILITY_PRESET hidden)
target_link_options(arq_atr_libretro PRIVATE -Wl,--version-script=${CMAKE_CURRENT_SOURCE_DIR}/shared/libretro/link.T -Wl,--no-undefined)
