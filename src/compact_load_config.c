#include <stddef.h>
#include <windows.h>

#if !defined(PICOCLICKER_XP_COMPACT) && !defined(PICOCLICKER_XP_LITE)
#define PICOCLICKER_GUARD_CONFIG
#endif

#ifndef PICOCLICKER_XP_COMPACT
extern UINT_PTR __security_cookie;
#endif

#ifdef _M_IX86
extern PVOID __safe_se_handler_table[];
extern BYTE __safe_se_handler_count;
#else
extern volatile PVOID __guard_dispatch_icall_fptr;
#endif
#ifdef PICOCLICKER_GUARD_CONFIG
extern volatile PVOID __guard_check_icall_fptr;
extern PVOID __guard_fids_table[];
extern ULONG __guard_fids_count;
extern ULONG __guard_flags;
#endif
#ifndef PICOCLICKER_MIN_LOAD_CONFIG
extern PVOID __guard_iat_table[];
extern ULONG __guard_iat_count;
extern PVOID __guard_longjmp_table[];
extern ULONG __guard_longjmp_count;
#endif

// Use the PE load configuration prefix through the last CFG table required by LLD.
typedef struct
{
    DWORD size;
    BYTE reserved[offsetof(IMAGE_LOAD_CONFIG_DIRECTORY, SecurityCookie) - sizeof(DWORD)];
    UINT_PTR securityCookie;
    UINT_PTR handlerTable;
    UINT_PTR handlerCount;
#ifdef PICOCLICKER_GUARD_CONFIG
    UINT_PTR checkFunction;
    UINT_PTR dispatchFunction;
    UINT_PTR functionTable;
    UINT_PTR functionCount;
    // Clang needs a pointer-sized initializer for LLD's absolute 32-bit flags.
    // On x64 the high DWORD is zero and covers the start of the unused CodeIntegrity field.
    UINT_PTR guardFlags;
#endif
#ifndef PICOCLICKER_MIN_LOAD_CONFIG
    BYTE codeIntegrityTail[sizeof(IMAGE_LOAD_CONFIG_CODE_INTEGRITY) + sizeof(DWORD) - sizeof(UINT_PTR)];
    UINT_PTR addressTakenIatTable;
    UINT_PTR addressTakenIatCount;
    UINT_PTR longJumpTable;
    UINT_PTR longJumpCount;
#endif
} LoadConfig;

#ifdef PICOCLICKER_GUARD_CONFIG
_Static_assert(offsetof(LoadConfig, guardFlags) == offsetof(IMAGE_LOAD_CONFIG_DIRECTORY, GuardFlags),
    "PE guard flags layout");
#endif
#ifdef PICOCLICKER_MIN_LOAD_CONFIG
#ifndef PICOCLICKER_GUARD_CONFIG
_Static_assert(sizeof(LoadConfig) == offsetof(IMAGE_LOAD_CONFIG_DIRECTORY, SEHandlerCount) + sizeof(UINT_PTR),
    "PE XP SafeSEH load configuration");
#else
_Static_assert(sizeof(LoadConfig) == offsetof(IMAGE_LOAD_CONFIG_DIRECTORY, GuardFlags) + sizeof(UINT_PTR),
    "PE experimental load configuration prefix");
#endif
#else
_Static_assert(offsetof(LoadConfig, addressTakenIatTable) ==
    offsetof(IMAGE_LOAD_CONFIG_DIRECTORY, GuardAddressTakenIatEntryTable), "PE address-taken IAT table layout");
_Static_assert(sizeof(LoadConfig) == offsetof(IMAGE_LOAD_CONFIG_DIRECTORY, DynamicValueRelocTable),
    "PE load configuration prefix");
#endif

// The linker provides table entries and encodes the counts and flags as absolute symbols.
const LoadConfig _load_config_used =
{
    .size = sizeof(LoadConfig),
    // XP Legacy has no stack-cookie instrumentation or cookie storage.
#ifndef PICOCLICKER_XP_COMPACT
    .securityCookie = (UINT_PTR)&__security_cookie,
#endif
#ifdef _M_IX86
    .handlerTable = (UINT_PTR)__safe_se_handler_table,
    .handlerCount = (UINT_PTR)&__safe_se_handler_count,
#else
    .dispatchFunction = (UINT_PTR)&__guard_dispatch_icall_fptr,
#endif
#ifdef PICOCLICKER_GUARD_CONFIG
    .checkFunction = (UINT_PTR)&__guard_check_icall_fptr,
    .functionTable = (UINT_PTR)__guard_fids_table,
    .functionCount = (UINT_PTR)&__guard_fids_count,
    .guardFlags = (UINT_PTR)&__guard_flags,
#endif
#ifndef PICOCLICKER_MIN_LOAD_CONFIG
    .addressTakenIatTable = (UINT_PTR)__guard_iat_table,
    .addressTakenIatCount = (UINT_PTR)&__guard_iat_count,
    .longJumpTable = (UINT_PTR)__guard_longjmp_table,
    .longJumpCount = (UINT_PTR)&__guard_longjmp_count
#endif
};
