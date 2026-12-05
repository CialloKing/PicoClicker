cmake_minimum_required(VERSION 3.29)
project(PicoClicker VERSION 0.4.45 LANGUAGES C CXX RC)

if(NOT WIN32 OR NOT MSVC)
    message(FATAL_ERROR "PicoClicker requires the Windows SDK and an MSVC-compatible compiler.")
endif()

add_executable(PicoPE EXCLUDE_FROM_ALL
    tools/main.cpp tools/io.cpp tools/dialog.cpp tools/pe.cpp tools/compact.cpp
    tools/experimental.cpp tools/xp.cpp tools/release.cpp tools/release_verify.cpp
)
set_target_properties(PicoPE PROPERTIES
    CXX_STANDARD 20
    CXX_STANDARD_REQUIRED YES
    CXX_EXTENSIONS NO
    MSVC_RUNTIME_LIBRARY MultiThreaded
)
target_compile_options(PicoPE PRIVATE /W4 /WX /utf-8)
target_compile_definitions(PicoPE PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX)
target_link_libraries(PicoPE PRIVATE bcrypt)

set_property(SOURCE src/clicker.rc APPEND PROPERTY OBJECT_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/src/clicker.manifest")
set(compile_options /W4 /WX /utf-8 /GS /guard:cf)
set(link_options)

if(CMAKE_C_COMPILER_ID STREQUAL "MSVC")
    list(APPEND compile_options /O1 /Gw /GL)
    list(APPEND link_options /LTCG)
    set(toolchain "MSVC ${CMAKE_C_COMPILER_VERSION}")
elseif(CMAKE_C_COMPILER_ID STREQUAL "Clang")
    list(APPEND compile_options /clang:-Oz)
    set(toolchain "clang-cl ${CMAKE_C_COMPILER_VERSION}")
    if(CMAKE_LINKER_TYPE STREQUAL "LLD")
        # Native x64 objects produced a smaller code section in the full and ThinLTO comparisons.
        if(NOT CMAKE_C_COMPILER_ARCHITECTURE_ID STREQUAL "x64")
            list(APPEND compile_options /clang:-flto)
        endif()
        if(CMAKE_C_COMPILER_ARCHITECTURE_ID STREQUAL "X86")
            # The clicker only needs scalar integer operations. Keep their smaller x86 encoding.
            list(APPEND compile_options /clang:-mno-sse /clang:-mno-sse2)
        endif()
        if(CMAKE_C_COMPILER_ARCHITECTURE_ID MATCHES "^(X86|x64)$")
            # The 64-byte MZ image exits in DOS with code 1 (B8 01 4C CD 21 at offset 0x30).
            # It leaves room for the PE headers to fit in one 512-byte block after packing.
            set(dos_stub "${CMAKE_CURRENT_SOURCE_DIR}/src/x86-dos-stub.bin")
            list(APPEND link_options "/STUB:${dos_stub}")
        endif()
        string(APPEND toolchain " + LLD")
    elseif(CMAKE_LINKER_TYPE STREQUAL "MSVC")
        string(APPEND toolchain " + MSVC linker")
        if(CMAKE_C_COMPILER_ARCHITECTURE_ID STREQUAL "x64")
            # Omit the POGO section-group debug metadata when the linker accepts the switch.
            include(CheckLinkerFlag)
            check_linker_flag(C "/NOCOFFGRPINFO" PICO_HAVE_NOCOFFGRPINFO)
            if(PICO_HAVE_NOCOFFGRPINFO)
                list(APPEND link_options /NOCOFFGRPINFO)
            endif()
        endif()
    endif()
    if(CMAKE_C_COMPILER_ARCHITECTURE_ID STREQUAL "x64" AND CMAKE_LINKER_TYPE STREQUAL "MSVC")
        # The MSVC linker builds still use the CRT's full load config and its GuardMemcpy slot.
        set(guard_memcpy_source src/compact_memcpy.c)
        set_property(SOURCE src/compact_memcpy.c APPEND PROPERTY COMPILE_OPTIONS /clang:-ffreestanding)
    endif()
    if(CMAKE_SIZEOF_VOID_P EQUAL 8 AND (CMAKE_LINKER_TYPE STREQUAL "MSVC" OR
        (CMAKE_LINKER_TYPE STREQUAL "LLD" AND CMAKE_C_COMPILER_ARCHITECTURE_ID STREQUAL "x64")))
        set(merge_pdata TRUE)
    endif()
else()
    message(FATAL_ERROR "Use cl or clang-cl for the PicoClicker release build.")
endif()

if(CMAKE_SIZEOF_VOID_P EQUAL 4)
    list(APPEND link_options /SAFESEH)
endif()

# The standard editions supply their own manifest resource. Link only the CRT support
# reached from the custom entry.
list(APPEND link_options
    /MANIFEST:NO /ENTRY:PicoClickerEntry /NODEFAULTLIB
    /OPT:REF /OPT:ICF /INCREMENTAL:NO
    /DYNAMICBASE /NXCOMPAT /GUARD:CF
)

option(PICOCLICKER_STANDARD_LOADER_COOKIE "Use the loader cookie and compact imports in the full edition" OFF)
option(PICOCLICKER_LEGACY "Build an x86 Windows XP-compatible Lite edition" OFF)
set(lite_targets PicoClickerLite)
set(loader_cookie_targets)
if(CMAKE_C_COMPILER_ID STREQUAL "Clang" AND CMAKE_LINKER_TYPE STREQUAL "LLD" AND
    CMAKE_C_COMPILER_ARCHITECTURE_ID MATCHES "^(X86|x64)$")
    set(compact_import_targets PicoClickerLite)
    list(APPEND loader_cookie_targets PicoClickerLite)
    if(PICOCLICKER_STANDARD_LOADER_COOKIE)
        list(APPEND loader_cookie_targets PicoClicker)
        list(APPEND compact_import_targets PicoClicker)
    endif()
    list(APPEND lite_targets PicoClickerExperimentalImage)
    list(APPEND loader_cookie_targets PicoClickerExperimentalImage)
elseif(PICOCLICKER_STANDARD_LOADER_COOKIE)
    message(FATAL_ERROR "The standard loader cookie option requires x86 or x64 clang-cl and LLD.")
endif()
set(clicker_targets PicoClicker ${lite_targets})

foreach(clicker IN LISTS clicker_targets)
    add_executable(${clicker} WIN32 src/clicker.c)
    set_target_properties(${clicker} PROPERTIES
        C_STANDARD 11
        C_STANDARD_REQUIRED YES
        C_EXTENSIONS NO
        MSVC_RUNTIME_LIBRARY MultiThreaded
    )
    target_compile_definitions(${clicker} PRIVATE WIN32_LEAN_AND_MEAN _WIN32_WINNT=0x0A00)
    if(clicker STREQUAL "PicoClickerExperimentalImage")
        target_compile_definitions(${clicker} PRIVATE PICOCLICKER_ASCII)
    else()
        target_sources(${clicker} PRIVATE src/clicker.rc)
        target_compile_definitions(${clicker} PRIVATE UNICODE _UNICODE)
        if(NOT clicker IN_LIST compact_import_targets)
            target_link_libraries(${clicker} PRIVATE kernel32 user32)
        endif()
    endif()
    target_compile_options(${clicker} PRIVATE "$<$<COMPILE_LANGUAGE:C>:${compile_options}>")
    target_link_options(${clicker} PRIVATE ${link_options})
    if(merge_pdata)
        if(clicker STREQUAL "PicoClickerExperimentalImage" OR
            (clicker STREQUAL "PicoClicker" AND PICOCLICKER_STANDARD_LOADER_COOKIE))
            # Fit the runtime function table and unwind records in the .text alignment space.
            target_link_options(${clicker} PRIVATE /MERGE:.pdata=.text /MERGE:.xdata=.text)
        else()
            target_link_options(${clicker} PRIVATE /MERGE:.pdata=.rdata)
        endif()
    endif()
    target_link_libraries(${clicker} PRIVATE libcmt libvcruntime)
    if(dos_stub)
        set_property(TARGET ${clicker} APPEND PROPERTY LINK_DEPENDS "${dos_stub}")
    endif()
endforeach()

if(PICOCLICKER_LEGACY)
    if(NOT CMAKE_C_COMPILER_ARCHITECTURE_ID STREQUAL "X86")
        message(FATAL_ERROR "The initial Windows XP Legacy edition supports x86 only.")
    endif()

    set(legacy_compile_options ${compile_options})
    list(REMOVE_ITEM legacy_compile_options /guard:cf)
    if(NOT CMAKE_C_COMPILER_ID STREQUAL "Clang" OR NOT CMAKE_LINKER_TYPE STREQUAL "LLD")
        message(FATAL_ERROR "The XP build requires clang-cl and LLD.")
    endif()

    set(experimental_dir "${CMAKE_CURRENT_BINARY_DIR}")
    add_executable(PicoClickerXPLiteImage WIN32 src/clicker.c src/clicker.rc src/compact_load_config.c)
    set_target_properties(PicoClickerXPLiteImage PROPERTIES
        EXCLUDE_FROM_ALL TRUE
        OUTPUT_NAME PicoClicker-XP-Lite-linked
        C_STANDARD 11
        C_STANDARD_REQUIRED YES
        C_EXTENSIONS NO
        MSVC_RUNTIME_LIBRARY MultiThreaded
    )
    # The PE32 prefix retains the stack cookie and SafeSEH fields. Reserve room
    # to pack the original resource tree and constants in one read-only section.
    target_compile_definitions(PicoClickerXPLiteImage PRIVATE
        WIN32_LEAN_AND_MEAN UNICODE _UNICODE _WIN32_WINNT=0x0501
        PICOCLICKER_LITE PICOCLICKER_LEGACY PICOCLICKER_XP_LITE PICOCLICKER_ASM_RUN
        PICOCLICKER_MIN_LOAD_CONFIG PICO_RESOURCE_PREFIX=736
    )
    target_compile_options(PicoClickerXPLiteImage PRIVATE "$<$<COMPILE_LANGUAGE:C>:${legacy_compile_options}>")
    target_link_options(PicoClickerXPLiteImage PRIVATE
        /MANIFEST:NO /ENTRY:PicoClickerEntry /NODEFAULTLIB
        /OPT:REF /OPT:ICF /INCREMENTAL:NO /DYNAMICBASE /NXCOMPAT
        /GUARD:NO /SAFESEH /SUBSYSTEM:WINDOWS,5.01
        /INCLUDE:_PicoResourcePrefix /INCLUDE:PicoImportDescriptors /MERGE:.rdata=.rpack "/STUB:${dos_stub}"
    )
    set_property(TARGET PicoClickerXPLiteImage APPEND PROPERTY LINK_DEPENDS "${dos_stub}")
    target_link_libraries(PicoClickerXPLiteImage PRIVATE kernel32 user32 libcmt libvcruntime)
    set(xp_lite_import_source "${CMAKE_CURRENT_SOURCE_DIR}/src/compact_unicode_imports.S")
    set(xp_lite_imports "${experimental_dir}/PicoClicker-XP-LiteImports")
    add_custom_command(
        OUTPUT "${xp_lite_imports}.obj"
        BYPRODUCTS "${xp_lite_imports}.asm"
        COMMAND "${CMAKE_C_COMPILER}" "--target=i686-pc-windows-msvc" /nologo /c
            /DPICOCLICKER_LITE /DPICOCLICKER_XP_LITE
            "/Fo${xp_lite_imports}.obj" "/Fa${xp_lite_imports}.asm" "${xp_lite_import_source}"
        DEPENDS "${xp_lite_import_source}" src/compact_iat.inc src/compact_guard_slots.inc
            src/compact_loop.inc src/compact_run_x86.inc src/compact_dialog_x86.inc
            src/compact_cookie.h src/resource.h
        VERBATIM
    )
    target_sources(PicoClickerXPLiteImage PRIVATE src/compact_lite_ui.c "${xp_lite_imports}.obj")
    set(xp_lite_exe "${experimental_dir}/PicoClicker-XP-Lite.exe")
    add_custom_command(
        OUTPUT "${xp_lite_exe}"
        COMMAND "$<TARGET_FILE:PicoPE>" compact-pe standard
            "$<TARGET_FILE:PicoClickerXPLiteImage>" "${xp_lite_exe}"
        DEPENDS PicoClickerXPLiteImage PicoPE
        COMMENT "Packing the XP Lite PE"
        VERBATIM
    )
    add_custom_target(PicoClickerLegacy ALL DEPENDS "${xp_lite_exe}")

    add_executable(PicoClickerXPLegacyImage WIN32 src/clicker.c)
    set_target_properties(PicoClickerXPLegacyImage PROPERTIES
        EXCLUDE_FROM_ALL TRUE
        OUTPUT_NAME PicoClicker-XP-Legacy-linked
        C_STANDARD 11
        C_STANDARD_REQUIRED YES
        C_EXTENSIONS NO
        MSVC_RUNTIME_LIBRARY MultiThreaded
    )
    target_compile_definitions(PicoClickerXPLegacyImage PRIVATE
        WIN32_LEAN_AND_MEAN _WIN32_WINNT=0x0501
        PICOCLICKER_LITE PICOCLICKER_LEGACY PICOCLICKER_ASCII
        PICOCLICKER_ASM_RUN PICOCLICKER_XP_COMPACT
    )
    target_compile_options(PicoClickerXPLegacyImage PRIVATE
        "$<$<COMPILE_LANGUAGE:C>:${legacy_compile_options}>"
        /GS- /guard:cf-
    )
    target_link_options(PicoClickerXPLegacyImage PRIVATE
        /MANIFEST:NO /ENTRY:PicoClickerEntry /NODEFAULTLIB
        /OPT:REF /OPT:ICF /INCREMENTAL:NO /DYNAMICBASE /NXCOMPAT
        /GUARD:NO /SAFESEH /SUBSYSTEM:WINDOWS,5.01 /MAP
        /SECTION:.rdata,RW
    )
    if(dos_stub)
        target_link_options(PicoClickerXPLegacyImage PRIVATE "/STUB:${dos_stub}")
        set_property(TARGET PicoClickerXPLegacyImage APPEND PROPERTY LINK_DEPENDS "${dos_stub}")
    endif()
    set(xp_dialog_resource "${experimental_dir}/PicoClicker-XP-LegacyDialog.res")
    set(xp_dialog_template "${experimental_dir}/PicoClicker-XP-LegacyDialog.inc")
    add_custom_command(
        OUTPUT "${xp_dialog_resource}"
        COMMAND "${CMAKE_COMMAND}" -E make_directory "${experimental_dir}"
        COMMAND "${CMAKE_RC_COMPILER}" /nologo /dPICOCLICKER_LITE /dPICOCLICKER_ASCII
            /dPICOCLICKER_LEGACY /dPICOCLICKER_LEGACY_EXPERIMENTAL /dPICOCLICKER_DIALOG_ONLY
            /fo "${xp_dialog_resource}" "${CMAKE_CURRENT_SOURCE_DIR}/src/clicker.rc"
        DEPENDS src/clicker.rc src/resource.h
        VERBATIM
    )
    add_custom_command(
        OUTPUT "${xp_dialog_template}"
        COMMAND "$<TARGET_FILE:PicoPE>" extract-dialog xp "${xp_dialog_resource}" "${xp_dialog_template}"
        DEPENDS PicoPE "${xp_dialog_resource}"
        VERBATIM
    )
    set(xp_import_object "${experimental_dir}/PicoClicker-XP-LegacyAsm.obj")
    add_custom_command(
        OUTPUT "${xp_import_object}"
        BYPRODUCTS "${experimental_dir}/PicoClicker-XP-LegacyAsm.asm"
        COMMAND "${CMAKE_C_COMPILER}" "--target=i686-pc-windows-msvc" /nologo /c
            /DPICOCLICKER_XP "/DPICO_DIALOG_TEMPLATE=\"${xp_dialog_template}\""
            "/Fo${xp_import_object}" "/Fa${experimental_dir}/PicoClicker-XP-LegacyAsm.asm"
            "${CMAKE_CURRENT_SOURCE_DIR}/src/compact_imports.S"
        DEPENDS src/compact_imports.S src/compact_loop.inc src/compact_run_x86.inc
            src/compact_dialog_x86.inc src/compact_cookie.h src/resource.h "${xp_dialog_template}"
            src/compact_iat.inc src/compact_guard_slots.inc
        VERBATIM
    )
    target_sources(PicoClickerXPLegacyImage PRIVATE "${xp_import_object}")
    target_link_options(PicoClickerXPLegacyImage PRIVATE /INCLUDE:PicoImportDescriptors)
    set(xp_legacy_exe "${experimental_dir}/PicoClicker-XP-Legacy.exe")
    add_custom_command(
        OUTPUT "${xp_legacy_exe}"
        COMMAND "$<TARGET_FILE:PicoPE>" compact-pe xp
            "$<TARGET_FILE:PicoClickerXPLegacyImage>" "${xp_legacy_exe}"
        DEPENDS PicoClickerXPLegacyImage PicoPE
        COMMENT "Packing the XP Legacy compact PE"
        VERBATIM
    )
    add_custom_target(PicoClickerXPLegacy DEPENDS "${xp_legacy_exe}")

    set(PICOCLICKER_CRINKLER "" CACHE FILEPATH "Crinkler.exe for the optional XP Extreme target")
    option(PICOCLICKER_XP_TINYIMPORT "Enable the separate XP Extreme TinyImport target" OFF)
    option(PICOCLICKER_XP_EXTREME_REPORT "Write Crinkler compression reports for XP Extreme" OFF)
    if(PICOCLICKER_CRINKLER)
        find_library(PICOCLICKER_XP_KERNEL32 NAMES kernel32 HINTS ENV LIB REQUIRED)
        find_library(PICOCLICKER_XP_USER32 NAMES user32 HINTS ENV LIB REQUIRED)
        set(xp_extreme_dialog "${experimental_dir}/PicoClicker-XP-ExtremeDialog.bin")
        add_custom_command(
            OUTPUT "${xp_extreme_dialog}"
            COMMAND "$<TARGET_FILE:PicoPE>" extract-dialog raw "${xp_dialog_resource}" "${xp_extreme_dialog}"
            DEPENDS PicoPE "${xp_dialog_resource}"
            VERBATIM
        )
        function(add_xp_extreme_target target stem tiny_import)
            # Each import mode favors a different encoding of the mouse input flags.
            set(compile_option)
            set(link_option /OVERRIDEALIGNMENTS)
            if(tiny_import)
                set(compile_option /DPICOCLICKER_XP_TINYIMPORT)
                list(APPEND link_option /TINYIMPORT)
            endif()
            set(object "${experimental_dir}/${stem}Asm.obj")
            add_custom_command(
                OUTPUT "${object}"
                COMMAND "${CMAKE_C_COMPILER}" "--target=i686-pc-windows-msvc" /nologo /c
                    /DPICOCLICKER_XP /DPICOCLICKER_XP_EXTREME ${compile_option}
                    "/DPICO_DIALOG_TEMPLATE=\"${xp_extreme_dialog}\""
                    "/Fo${object}" "${CMAKE_CURRENT_SOURCE_DIR}/src/compact_imports.S"
                DEPENDS src/compact_imports.S src/compact_loop.inc src/compact_run_x86.inc
                    src/compact_dialog_x86.inc src/compact_cookie.h src/resource.h
                    src/compact_iat.inc src/compact_guard_slots.inc "${xp_extreme_dialog}"
                VERBATIM
            )
            set(exe "${experimental_dir}/${stem}.exe")
            set(staging "${experimental_dir}/${stem}-staging.exe")
            set(check "${CMAKE_CURRENT_SOURCE_DIR}/cmake/CheckXpExtreme.cmake")
            set(outputs "${exe}")
            set(report_option)
            if(PICOCLICKER_XP_EXTREME_REPORT)
                set(report "${experimental_dir}/${stem}-report.html")
                list(APPEND outputs "${report}")
                set(report_option "/REPORT:${report}")
            endif()
            add_custom_command(
                OUTPUT ${outputs}
                COMMAND "${PICOCLICKER_CRINKLER}" "/OUT:${staging}" /ENTRY:PicoClickerEntry
                    /NODEFAULTLIB /SUBSYSTEM:WINDOWS,5.01 /TINYHEADER /ORDERTRIES:50
                    ${report_option} ${link_option}
                    "${object}" "${PICOCLICKER_XP_KERNEL32}" "${PICOCLICKER_XP_USER32}"
                COMMAND "${CMAKE_COMMAND}" "-DPICOPE=$<TARGET_FILE:PicoPE>" "-DINPUT=${staging}" "-DOUTPUT=${exe}"
                    -P "${check}"
                DEPENDS PicoPE "${object}" "${PICOCLICKER_CRINKLER}" "${check}"
                    "${PICOCLICKER_XP_KERNEL32}" "${PICOCLICKER_XP_USER32}"
                COMMENT "Linking ${stem}"
                VERBATIM
            )
            add_custom_target(${target} DEPENDS ${outputs})
        endfunction()

        add_xp_extreme_target(PicoClickerXPExtreme PicoClicker-XP-Extreme OFF)
        if(PICOCLICKER_XP_TINYIMPORT)
            # Keep the normal import image available even when testing TinyImport.
            add_xp_extreme_target(PicoClickerXPExtremeTinyImport PicoClicker-XP-Extreme-TinyImport ON)
        endif()
    endif()
endif()

if(guard_memcpy_source)
    target_sources(PicoClicker PRIVATE ${guard_memcpy_source})
    target_sources(PicoClickerLite PRIVATE ${guard_memcpy_source})
endif()

if(CMAKE_C_COMPILER_ID STREQUAL "Clang" AND CMAKE_LINKER_TYPE STREQUAL "LLD")
    # Reserve a prefix the size of the resource tree in the editions where sharing a
    # read-only section saves a file block. Keep the original resources until packing.
    if(CMAKE_C_COMPILER_ARCHITECTURE_ID STREQUAL "X86")
        # The shorter PE32 load configuration leaves more room for relocations and resources.
        foreach(clicker IN LISTS clicker_targets)
            target_sources(${clicker} PRIVATE src/compact_load_config.c)
        endforeach()
        target_link_options(PicoClickerLite PRIVATE /INCLUDE:_PicoResourcePrefix /MERGE:.rdata=.rpack)
        if(PICOCLICKER_STANDARD_LOADER_COOKIE)
            target_compile_definitions(PicoClicker PRIVATE PICO_RESOURCE_PREFIX=792)
            target_link_options(PicoClicker PRIVATE /INCLUDE:_PicoResourcePrefix /MERGE:.rdata=.rpack)
            # The x86 message loop is generated during LTO. Pass the size settings to LLD.
            include(CheckLinkerFlag)
            set(dialog_lto_flags /mllvm:-disable-machine-licm /mllvm:-x86-br-merging-base-cost=-1)
            check_linker_flag(C "${dialog_lto_flags}" PICO_HAVE_DIALOG_LTO_FLAGS)
            if(PICO_HAVE_DIALOG_LTO_FLAGS)
                target_link_options(PicoClicker PRIVATE ${dialog_lto_flags})
            endif()
        endif()
    elseif(CMAKE_C_COMPILER_ARCHITECTURE_ID STREQUAL "x64")
        # In the full dialog, branching directly and loading imports at the call sites
        # saves registers and shortens the message loop. LLVM's private flags can vary by version.
        include(CheckCCompilerFlag)
        set(dialog_size_flags "/clang:-mllvm /clang:-disable-machine-licm /clang:-mllvm /clang:-x86-br-merging-base-cost=-1")
        check_c_compiler_flag("${dialog_size_flags}" PICO_HAVE_DIALOG_SIZE_FLAGS)
        if(PICO_HAVE_DIALOG_SIZE_FLAGS)
            foreach(clicker PicoClicker PicoClickerLite)
                target_compile_options(${clicker} PRIVATE "$<$<COMPILE_LANGUAGE:C>:SHELL:${dialog_size_flags}>")
            endforeach()
        endif()
        # Packing checks each map for references to guard slots past the compact CFG prefix.
        foreach(clicker IN LISTS clicker_targets)
            target_sources(${clicker} PRIVATE src/compact_load_config.c)
            target_link_options(${clicker} PRIVATE /MAP)
            if(NOT clicker STREQUAL "PicoClickerExperimentalImage")
                target_link_options(${clicker} PRIVATE /INCLUDE:PicoResourcePrefix /MERGE:.rdata=.rpack)
            endif()
        endforeach()
        target_compile_definitions(PicoClicker PRIVATE PICO_RESOURCE_PREFIX=792)
    endif()
    if(CMAKE_C_COMPILER_ARCHITECTURE_ID MATCHES "^(X86|x64)$")
        target_compile_definitions(PicoClickerLite PRIVATE PICO_RESOURCE_PREFIX=728)
    endif()
endif()

# The same definition controls both the code and the compiled dialog.
foreach(clicker IN LISTS lite_targets)
    target_compile_definitions(${clicker} PRIVATE PICOCLICKER_LITE)
endforeach()
set_target_properties(PicoClickerLite PROPERTIES OUTPUT_NAME PicoClicker-Lite)

# The loader replaces the cookie sentinel for the modern subsystem version.
foreach(clicker IN LISTS loader_cookie_targets)
    target_compile_definitions(${clicker} PRIVATE PICOCLICKER_LOADER_COOKIE)
    target_link_options(${clicker} PRIVATE /SUBSYSTEM:WINDOWS,6.03)
endforeach()

if(compact_import_targets)
    target_compile_definitions(PicoClickerLite PRIVATE PICOCLICKER_ASM_RUN)
    target_sources(PicoClickerLite PRIVATE src/compact_lite_ui.c)
    # An omitted compact import must fail at link time.
    set(CMAKE_C_STANDARD_LIBRARIES "")
    get_property(multi_config GLOBAL PROPERTY GENERATOR_IS_MULTI_CONFIG)
    set(assembly_dir "${CMAKE_CURRENT_BINARY_DIR}")
    if(multi_config)
        string(APPEND assembly_dir "/$<CONFIG>")
    endif()
    if(CMAKE_C_COMPILER_ARCHITECTURE_ID STREQUAL "X86")
        set(import_triple i686-pc-windows-msvc)
        set(loop_arch x86)
    else()
        set(import_triple x86_64-pc-windows-msvc)
        set(loop_arch x64)
    endif()
    set(loop_sources src/compact_loop.inc src/compact_run_${loop_arch}.inc src/compact_dialog_${loop_arch}.inc
        src/compact_cookie.h src/resource.h)
    set(unicode_import_source "${CMAKE_CURRENT_SOURCE_DIR}/src/compact_unicode_imports.S")
    foreach(clicker IN LISTS compact_import_targets)
        set(import_define)
        set(import_dependencies)
        if(clicker STREQUAL "PicoClickerLite")
            set(import_define /DPICOCLICKER_LITE)
            set(import_dependencies ${loop_sources})
        endif()
        set(import_stem "${assembly_dir}/${clicker}Imports")
        add_custom_command(
            OUTPUT "${import_stem}.obj"
            BYPRODUCTS "${import_stem}.asm"
            COMMAND "${CMAKE_COMMAND}" -E make_directory "${assembly_dir}"
            COMMAND "${CMAKE_C_COMPILER}" "--target=${import_triple}" /nologo /c ${import_define}
                "/Fo${import_stem}.obj" "/Fa${import_stem}.asm" "${unicode_import_source}"
            DEPENDS "${unicode_import_source}" src/compact_iat.inc src/compact_guard_slots.inc ${import_dependencies}
            VERBATIM
        )
        target_sources(${clicker} PRIVATE "${import_stem}.obj")
        target_link_options(${clicker} PRIVATE /INCLUDE:PicoImportDescriptors)
    endforeach()
endif()

if(TARGET PicoClickerExperimentalImage)
    set_target_properties(PicoClickerExperimentalImage PROPERTIES
        EXCLUDE_FROM_ALL TRUE
        OUTPUT_NAME PicoClicker-Experimental-linked
    )
    set(experimental_dir "${assembly_dir}")
    target_compile_definitions(PicoClickerExperimentalImage PRIVATE PICOCLICKER_ASM_RUN PICOCLICKER_MIN_LOAD_CONFIG)
    target_link_options(PicoClickerExperimentalImage PRIVATE /GUARD:CF,NOLONGJMP /MAP)
    set(dialog_resource "${experimental_dir}/PicoClicker-ExperimentalDialog.res")
    set(dialog_template "${experimental_dir}/PicoClicker-ExperimentalDialog.inc")
    add_custom_command(
        OUTPUT "${dialog_template}"
        BYPRODUCTS "${dialog_resource}"
        COMMAND "${CMAKE_COMMAND}" -E make_directory "${experimental_dir}"
        COMMAND "${CMAKE_RC_COMPILER}" /nologo /dPICOCLICKER_LITE /dPICOCLICKER_ASCII /dPICOCLICKER_DIALOG_ONLY
            /fo "${dialog_resource}" "${CMAKE_CURRENT_SOURCE_DIR}/src/clicker.rc"
        COMMAND "$<TARGET_FILE:PicoPE>" extract-dialog words "${dialog_resource}" "${dialog_template}"
        DEPENDS PicoPE src/clicker.rc src/resource.h
        VERBATIM
    )
    set(import_source "${CMAKE_CURRENT_SOURCE_DIR}/src/compact_imports.S")
    set(import_object "${experimental_dir}/PicoClicker-ExperimentalAsm.obj")
    add_custom_command(
        OUTPUT "${import_object}"
        BYPRODUCTS "${experimental_dir}/PicoClicker-ExperimentalAsm.asm"
        COMMAND "${CMAKE_COMMAND}" -E make_directory "${experimental_dir}"
        COMMAND "${CMAKE_C_COMPILER}" "--target=${import_triple}" /nologo /c
            "/DPICO_DIALOG_TEMPLATE=\"${dialog_template}\""
            "/Fo${import_object}" "/Fa${experimental_dir}/PicoClicker-ExperimentalAsm.asm" "${import_source}"
        DEPENDS "${import_source}" ${loop_sources} "${dialog_template}" src/compact_iat.inc src/compact_guard_slots.inc
        VERBATIM
    )
    target_sources(PicoClickerExperimentalImage PRIVATE "${import_object}")
    target_link_options(PicoClickerExperimentalImage PRIVATE /INCLUDE:PicoImportDescriptors)

    set(experimental_exe "${experimental_dir}/PicoClicker-Experimental.exe")
    add_custom_command(
        OUTPUT "${experimental_exe}"
        COMMAND "$<TARGET_FILE:PicoPE>" compact-pe experimental
            "$<TARGET_FILE:PicoClickerExperimentalImage>" "${experimental_exe}"
        DEPENDS PicoClickerExperimentalImage PicoPE
        COMMENT "Packing the experimental PicoClicker PE"
        VERBATIM
    )
    add_custom_target(PicoClickerExperimental DEPENDS "${experimental_exe}")
endif()

file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/release-info.txt"
    CONTENT "${PROJECT_VERSION}\n${toolchain}\n")
