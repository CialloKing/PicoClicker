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

.macro import_hint name
    // Reuse preceding bytes for the aligned hint. Windows checks the full name.
    .if (. - .Lhint_begin) % 2
        .set .Lhint_\name, . - 1
        .byte 0
    .else
        .set .Lhint_\name, . - 2
    .endif
    .asciz "\name"
.endm

.macro import name, stdcall_bytes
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
#ifndef PICOCLICKER_XP
    HINT_SECTION
    import_hint \name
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
#ifdef PICOCLICKER_XP
    // The linked image can run directly. PicoPE reads the two operand RVAs before
    // replacing this zero-filled workspace with the final RW section's virtual tail.
.Lxp_workspace_record:
    .ascii "XPWS"
    .rva .Lxp_state_disp, .Lxp_template_disp
.set .Lxp_record_size, . - .Lxp_workspace_record
    .space .Lxp_state_size + 2 * .Ldialog_words
#endif
.Lhint_begin:
    .short 0

.section .idata$5,"dr"
#ifdef __x86_64__
.p2align 3
#else
.p2align 2
#endif
#endif
