#ifdef PICOCLICKER_XP_EXTREME
// Crinkler supplies the import slots from the shared API list.
.macro import name, stdcall_bytes
    .macro .Lcall_\name modrm
        .byte 0xff, \modrm - 0x3e // Change the EBX operand to an absolute IAT slot.
        .long "__imp__\name@\stdcall_bytes"
    .endm
.endm

.macro end_iat
.endm
#else
#ifndef HINT_SECTION
#define HINT_SECTION .section .idata$6,"dr"
#endif

.macro descriptor dll
    .long 0, 0, 0
    .rva .L\dll\()_name
    .rva .L\dll\()_iat
.endm

.section .idata$2,"dr"
.globl PicoImportDescriptors
PicoImportDescriptors:
    descriptor kernel
    descriptor user
    // LLD appends the null import descriptor.

.macro import_hint name, begin=.Lhint_begin
    // Reuse preceding bytes for the aligned hint. Windows checks the full name.
    .if (. - \begin) % 2
        .set .Lhint_\name, . - 1
        .byte 0
    .else
        .set .Lhint_\name, . - 2
    .endif
    .asciz "\name"
.endm

.macro import name, stdcall_bytes, code_hint=0
#ifdef __i386__
    .globl "__imp__\name@\stdcall_bytes"
"__imp__\name@\stdcall_bytes":
#else
    .globl __imp_\name
__imp_\name:
#endif
    .set .Liat_\name, . - .Lkernel_iat
    .rva .Lhint_\name
#ifdef __x86_64__
    .long 0
#endif
#ifndef PICOCLICKER_EXPLICIT_IMPORT_HINTS
    .if \code_hint
        .section .text$names,"xr"
        import_hint \name, .Lcode_hint_begin
    .else
        HINT_SECTION
        import_hint \name
    .endif
    .section .idata$5,"dr"
#endif
.endm

.macro end_iat
    .long 0
#ifdef __x86_64__
    .long 0
#endif
.endm

HINT_SECTION
.p2align 1
.Lhint_begin:
    .short 0

#ifdef PICOCLICKER_XP_LITE
.section .text$names,"xr"
.p2align 1
.Lcode_hint_begin:
    .short 0
#endif

.section .idata$5,"dr"
#ifdef __x86_64__
.p2align 3
#else
.p2align 2
#endif
#endif
