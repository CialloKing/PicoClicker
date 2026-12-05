// Both editions run the same wait, timer and input paths. The dialog resource
// determines whether the callback needs a buffer of seven bytes or seven UTF-16 units.
#include "compact_cookie.h"
#ifdef PICOCLICKER_WIDE_DIALOG
#define EDIT_UNIT word
#define NEXT_DIGIT(reg) add reg, 2
.set .Ledit_space, 16
#else
#define EDIT_UNIT byte
#define NEXT_DIGIT(reg) inc reg
.set .Ledit_space, 8
#endif
// Win64 reserves 48 bytes for outgoing arguments, followed by the edit and cookie.
.set .Ldialog_stack, (48 + .Ledit_space + 8 + 15) & -16

// The loader cookie is kept only by editions that protect assembly stack frames.
#ifdef PICOCLICKER_XP_EXTREME
.set .Lcookie_disp, 0
#else
.section .idata$4,"dr"
#ifdef PICOCLICKER_XP
.set .Liat_base_offset, .Liat_SendDlgItemMessageA
.set .Lcookie_disp, -.Liat_base_offset
.set .Lhotkey_status_offset, 5
#elif defined(PICOCLICKER_XP_LITE)
.set .Liat_base_offset, 0
#else
#ifdef __i386__
.set .Liat_base_offset, 0
.p2align 2
.globl ___security_cookie
___security_cookie:
    .long INITIAL_COOKIE
#else
.set .Liat_base_offset, .Lmodern_iat_base - .Lkernel_iat
.p2align 3
.globl __security_cookie
__security_cookie:
    .quad INITIAL_COOKIE
#endif
.set .Lcookie_disp, -__SIZEOF_POINTER__ - .Liat_base_offset
.if .Lcookie_disp < -128
    .error "The stack cookie must be within 128 bytes before the IAT base"
.endif
#endif
#endif

#if defined(__i386__) && !defined(PICOCLICKER_XP)
.macro x86_cookie instruction, reg
#ifdef PICOCLICKER_XP_LITE
    \instruction \reg, dword ptr [___security_cookie]
#else
    \instruction \reg, dword ptr [ebx + .Lcookie_disp]
#endif
.endm
#endif

#ifdef __x86_64__
.macro access_iat_cookie opcode, modrm
    // The x64 IAT base comes from a label difference, so force the checked disp8.
    .byte 0x48, \opcode, \modrm, .Lcookie_disp
.endm
#endif

// LLVM otherwise reserves a four-byte displacement for these section-relative constants.
// The same FF /2 encoding calls through EBX in PE32 and RBX in PE32+.
.macro call_import name, modrm=0x53, base=.Liat_base_offset
#ifdef PICOCLICKER_XP_EXTREME
    .Lcall_\name \modrm
#else
    .set .Ldisp\@, .Liat_\name - \base
    .if .Ldisp\@ < -128 || .Ldisp\@ > 127
        .error "Compact IAT displacement does not fit in one byte"
    .endif
    .if .Ldisp\@ == 0
        // The slot at the base needs no displacement byte.
        .byte 0xff, \modrm - 0x40
    .else
        .byte 0xff, \modrm, .Ldisp\@
    .endif
#endif
.endm

.macro tail_import name
    call_import \name, 0x63
.endm

#ifdef __i386__
#include "compact_run_x86.inc"
#else
#include "compact_run_x64.inc"

.macro x64_guard_stubs
.Lcheck_cookie:
    // SUB compares the full cookie and leaves RCX zero on success for DialogProc.
    access_iat_cookie 0x2b, 0x4b   // SUB RCX, [RBX+disp8]
    jne .Lcookie_failed
.Lguard_check_fallback:
    ret
.Lcookie_failed:
    xor ecx, ecx
    mov cl, 2                      // FAST_FAIL_STACK_COOKIE_CHECK
    int 0x29
    int3
.Lguard_dispatch_fallback:
    jmp rax
.endm

#ifndef PICOCLICKER_WIDE_DIALOG
// Keep the cookie check by its failure path in the gap before the CFG-aligned callback.
.intel_syntax noprefix
    x64_guard_stubs
#endif
#endif

#if defined(__i386__) && !defined(PICOCLICKER_WIDE_DIALOG) && !defined(PICOCLICKER_XP)
// The entry does not fall through to the callback, so the gap can also hold text.
.Lstop_label:  .asciz "Stop"
#endif

#ifdef __i386__
#include "compact_dialog_x86.inc"
#else
#include "compact_dialog_x64.inc"
#endif

.intel_syntax noprefix
.text
#if defined(PICOCLICKER_XP) && !defined(PICOCLICKER_XP_EXTREME)
    // Mark the relocatable tail for the XP header packer.
    .ascii "XPST"
.Lbusy:
    .asciz "Busy"
    .if . - .Lbusy != .Lhotkey_status_offset
        .error "The hotkey status pair must keep its fixed stride"
    .endif
    .asciz "F1"
#endif
// Both assembly frames check their decoded stack cookie before returning or exiting.
// A mismatch still terminates through Windows FAST_FAIL_STACK_COOKIE_CHECK.
#ifndef PICOCLICKER_XP
#ifdef __i386__
.Lcheck_cookie:
    x86_cookie cmp, ecx
    jne .Lcookie_failed
.Lguard_check_fallback:
    ret
.Lcookie_failed:
#ifdef PICOCLICKER_XP_LITE
    push 13                        // Avoid the Vista-era fast-fail instruction on XP.
    call_import ExitProcess
#else
    push 2                         // FAST_FAIL_STACK_COOKIE_CHECK
    pop ecx
    int 0x29
#endif
    int3
#elif defined(PICOCLICKER_WIDE_DIALOG)
    x64_guard_stubs                // The Unicode loop has different alignment padding.
#else
.Lstop_label:  .asciz "Stop"
#endif

#include "compact_guard_slots.inc"
#endif
