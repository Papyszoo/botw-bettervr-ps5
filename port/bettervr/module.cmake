# SPDX-License-Identifier: GPL-3.0-or-later
# BotW-BetterVR on PS5: what BetterVR's own src/CMakeLists.txt takes from the port while it is built into
# PS5-ECAM's Cemu (CEMU_PS5; patches/bettervr, tools/build-cemu.sh's CEMU_EXTERNAL_MODULES). Included
# there, after add_library(BetterVR ...), in place of platform_linux.cpp.
#
#   PlatformPS5.cpp  the platform functions, the log in the boot log and the generic atomic functions
#   xr/runtime.cpp   the OpenXR runtime over hmd2, the one that answers the module's xr functions (the
#                    vendored loader is not built: dependencies/CMakeLists.txt)
#   utils/embedded_resources_linux.S  BetterVR's EFT particle shader blob, embedded in the executable as its
#                    Linux build does (Platform::GetParticleShaderResource); package.sh ships no copy of it

set(PS5_BETTERVR_DIR "${CMAKE_CURRENT_LIST_DIR}")
set(PS5_HMD2 "${CEMU_PS5_PORT_DIR}/../third_party/hmd2")
set(PS5_EMBEDDED_RESOURCES "${BETTERVR_ROOT}/src/utils/embedded_resources_linux.S")

enable_language(ASM)
target_sources(BetterVR PRIVATE
	"${PS5_BETTERVR_DIR}/PlatformPS5.cpp"
	"${PS5_BETTERVR_DIR}/xr/runtime.cpp"
	"${PS5_EMBEDDED_RESOURCES}"
)
set_source_files_properties("${PS5_EMBEDDED_RESOURCES}" PROPERTIES
	OBJECT_DEPENDS "${BETTERVR_PARTICLE_SHADERS}"
	COMPILE_DEFINITIONS "BETTERVR_PARTICLE_SHADERS_PATH=\"${BETTERVR_PARTICLE_SHADERS}\""
)
# neither is BetterVR's code: no pch.h in front of them
set_source_files_properties(
	"${PS5_BETTERVR_DIR}/PlatformPS5.cpp"
	"${PS5_BETTERVR_DIR}/xr/runtime.cpp"
	PROPERTIES SKIP_PRECOMPILE_HEADERS ON
)
target_include_directories(BetterVR PRIVATE "${PS5_HMD2}")
