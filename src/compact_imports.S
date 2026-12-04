#include "resource.h"

.if IDC_MIDDLE != IDC_LEFT + 1 || IDC_RIGHT != IDC_LEFT + 2
    .error "Mouse button flags must match the radio control IDs"
.endif
.if IDC_TOGGLE != IDC_RIGHT + 1
    .error "The toggle ID must follow the mouse button IDs"
.endif

// The experimental image resolves its unbound imports through FirstThunk.
// Use the explicit .gfids list for CFG. The other calls are direct or use fixed IAT slots.
// Make the omitted guard counts visible to pack.ps1 without allocating bytes for them.
#ifdef __i386__
// The x86 assembly installs no SEH handlers.
.set @feat.00, 0x801
.globl ___guard_iat_count, ___guard_longjmp_count
#else
.set @feat.00, 0x800
.globl __guard_iat_count, __guard_longjmp_count
#endif

#define PICOCLICKER_EXPLICIT_IMPORT_HINTS
#include "compact_iat.inc"

.Lkernel_iat:
#ifdef PICOCLICKER_XP
    import ExitProcess, 4
#endif
#ifndef PICOCLICKER_XP
    import CancelWaitableTimer, 4
    import CreateWaitableTimerExA, 16
    import ExitProcess, 4
    import SetWaitableTimer, 24
#endif
    end_iat

.Luser_iat:
#ifndef PICOCLICKER_XP
    import DispatchMessageA, 4
#ifdef __x86_64__
// Use the frequent dialog-message import at the center of the disp8 window.
.Lmodern_iat_base:
    import SendDlgItemMessageA, 20
#else
    import GetAncestor, 8
#endif
#endif
    import GetCursorPos, 4
#ifndef PICOCLICKER_XP
    import MessageBoxA, 16
#endif
#ifdef PICOCLICKER_XP
    import GetDlgItemInt, 16
#ifndef PICOCLICKER_XP_EXTREME
.Lxp_iat_base:
#endif
#endif
#ifdef __x86_64__
    import GetAncestor, 8
#else
    import SendDlgItemMessageA, 20
#endif
#ifndef PICOCLICKER_XP
    import SendInput, 12
    import MsgWaitForMultipleObjectsEx, 20
    import PeekMessageA, 20
    import SetProcessDpiAwarenessContext, 4
#else
    import GetAsyncKeyState, 4
    import SendInput, 12
    import DialogBoxIndirectParamA, 20
    import EndDialog, 8
    import KillTimer, 8
    import SetTimer, 16
#endif
    import RegisterHotKey, 16
#ifndef PICOCLICKER_XP
    import TranslateMessage, 4
#endif
#ifndef PICOCLICKER_XP
    import CreateDialogIndirectParamA, 20
    import WindowFromPoint, 8
#else
    import WindowFromPoint, 8
    // The packed DOS prefix puts this name at RVA 2, so its last thunk needs one byte.
    import GetAncestor, 8
#endif
    end_iat

#ifndef PICOCLICKER_XP_EXTREME
#ifdef PICOCLICKER_XP
// Keep slot order independent of the name batches placed in .text and the PE header.
HINT_SECTION
    import_hint SendInput
    import_hint SetTimer
.Lkernel_name:
    .asciz "KERNEL32.dll"
    import_hint SendDlgItemMessageA
    import_hint GetDlgItemInt
    import_hint GetAncestor
    import_hint RegisterHotKey
.Luser_name:
    .asciz "USER32.dll"
    import_hint DialogBoxIndirectParamA
    import_hint ExitProcess
    import_hint GetAsyncKeyState
    import_hint WindowFromPoint
    import_hint GetCursorPos
    import_hint EndDialog
    import_hint KillTimer
#else
// Name lengths and section padding differ across architectures. These orders
// let PicoPE pack each tail without changing the IAT slots used by the code.
HINT_SECTION
#ifdef __x86_64__
    import_hint DispatchMessageA
    import_hint CreateWaitableTimerExA
    import_hint MessageBoxA
    import_hint CancelWaitableTimer
    import_hint ExitProcess
    import_hint SendDlgItemMessageA
    import_hint SetWaitableTimer
    import_hint GetAncestor
    import_hint WindowFromPoint
    import_hint SetProcessDpiAwarenessContext
    import_hint MsgWaitForMultipleObjectsEx
    import_hint CreateDialogIndirectParamA
.Lkernel_name:
    // The loader supplies the same default extension used by the XP packer.
    .asciz "KERNEL32"
    import_hint PeekMessageA
    import_hint GetCursorPos
    import_hint TranslateMessage
    import_hint SendInput
    import_hint RegisterHotKey
.section .idata$7,"dr"
.Luser_name:
    .asciz "USER32"
#else
    import_hint MsgWaitForMultipleObjectsEx
    import_hint SetProcessDpiAwarenessContext
    import_hint WindowFromPoint
    import_hint GetAncestor
    import_hint SetWaitableTimer
    import_hint TranslateMessage
    import_hint CreateDialogIndirectParamA
    import_hint MessageBoxA
    import_hint SendInput
    import_hint PeekMessageA
    import_hint DispatchMessageA
    import_hint GetCursorPos
    import_hint CreateWaitableTimerExA
    import_hint ExitProcess
    import_hint RegisterHotKey
    import_hint CancelWaitableTimer
    import_hint SendDlgItemMessageA
.section .idata$7,"dr"
.Lkernel_name:
    .asciz "KERNEL32.dll"
.Luser_name:
    .asciz "USER32.dll"
#endif
#endif
#endif

#define CREATE_DIALOG_API CreateDialogIndirectParamA
#define DIALOG_TITLE .Ltitle
#define UI_API(x) x##A

#ifndef PICOCLICKER_XP
#ifdef __x86_64__
// Moving the template lowers the .rdata floor before the import-name tail.
.section .text$dialog,"xr"
#else
.section .rdata,"dr"
#endif
.Ldialog_encoding:
    .include PICO_DIALOG_TEMPLATE
#endif

// FirstThunk uses .idata$5. The unused lookup-table contribution can hold
// read-only data immediately before it. The packer verifies the cookie offset.
#ifdef PICOCLICKER_XP_EXTREME
// Crinkler can place the dialog independently of the byte-addressed strings.
.section .rdata$dialog,"dr"
.p2align 2
.Ldialog_template:
    .incbin PICO_DIALOG_TEMPLATE
.section .rdata$status,"dr"
#else
.section .idata$4,"dr"
#ifdef __i386__
.p2align 2
#else
.p2align 3
#endif
#endif
.Liat_text_begin:
#ifdef PICOCLICKER_XP
#ifndef PICOCLICKER_XP_EXTREME
// Keep the encoded Start label close enough to reach from the IAT with disp8.
.Ldialog_encoding:
    .include PICO_DIALOG_TEMPLATE
.Linterval:    .asciz "1-60000"
#endif
.Lclick_error:
.Ltimer_error: .asciz "Err"
#ifdef PICOCLICKER_XP_EXTREME
.Lbusy:        .asciz "Busy"
#endif
.Lf1:          .asciz "F1"
.Lon:          .asciz "On"
.Lstop_text:   .asciz "Stop"
#else
.Lui_error:    .asciz "UI Err"
.Lclick_error: .asciz "Click Err"
.Linterval:    .asciz "1-60000ms"
.Lbusy:        .asciz "F1 Busy"
.Lf1:          .asciz "F1"
.Lon:          .asciz "On"
.Lwait_error:
.Ltimer_error: .asciz "Timer Err"
#endif

#ifdef PICOCLICKER_XP_EXTREME
// Use the button table as the base to omit its displacement. Text can be on
// either side because all these accesses use signed byte offsets.
.Lxp_text_base:
#endif
.Lbutton_flags:
    .byte 2, 32, 8                 // MOUSEEVENTF_*DOWN in control ID order.
#ifdef PICOCLICKER_XP_EXTREME
.Lstart:       .asciz "Start"
.Linterval:    .asciz "1-60000"
.set .Liat_text_size, .Lxp_text_base - .Liat_text_begin
#define XP_EXTREME_TEXT_BASE edi
.set .Ltext_base_rm, 7             // The encoded register number of EDI.
#else
.set .Liat_text_size, (. - .Liat_text_begin + __SIZEOF_POINTER__ - 1) & -__SIZEOF_POINTER__
.set .Ltext_base_rm, 3             // EBX or RBX is the IAT base.
#endif
.macro load_button_flags
#ifdef PICOCLICKER_XP_EXTREME
    // The index is 0..2 and the table starts at the text base. Replace only AL.
    mov al, byte ptr [XP_EXTREME_TEXT_BASE + eax]
#else
    .set .Lbutton_disp, .Lbutton_flags - .Liat_text_begin - .Liat_text_size + .Lcookie_disp
    .if .Lbutton_disp < -128 || .Lbutton_disp > 127
        .error "Mouse button flags must be within a signed byte of the data base"
    .endif
    // LLVM reserves disp32 for the label difference, so emit the byte displacement.
#if defined(PICOCLICKER_XP) || defined(__x86_64__)
    // EAX already holds an index in the range 0..2. Replace just AL.
    .byte 0x8a, 0x44, .Ltext_base_rm, .Lbutton_disp
#else
    .if .Lbutton_disp == 0
        .byte 0x0f, 0xb6, 0x04, .Ltext_base_rm
    .else
        .byte 0x0f, 0xb6, 0x44, .Ltext_base_rm, .Lbutton_disp
    .endif
#endif
#endif
.endm

.macro load_status_text name
    .set .Ltext_disp\@, .L\name - .Liat_text_begin - .Liat_text_size + .Lcookie_disp
    .if .Ltext_disp\@ < -128 || .Ltext_disp\@ > 127
        .error "Read-only text must be within a signed byte of the data base"
    .endif
    // LLVM reserves disp32 for label differences. Emit LEA with disp8.
#ifdef __x86_64__
    .byte 0x48
#endif
    .byte 0x8d, 0x50 | .Ltext_base_rm, .Ltext_disp\@
.endm

.bss
.p2align 2
#ifdef PICOCLICKER_XP
_picoRunData:
    .space .Lxp_state_size
#endif
#ifndef PICOCLICKER_XP_EXTREME
.Ldialog_template:
    .space 2 * .Ldialog_words
#endif

// The encoder sizes the DWORD-aligned buffer and stream from the same RC template.
.macro decode_dialog
    .if .Ldecode_count <= 255
#ifndef PICOCLICKER_XP
        xor ecx, ecx
#endif
        mov cl, .Ldecode_count
    .else
        mov ecx, .Ldecode_count
    .endif
    cld
#ifdef PICOCLICKER_XP
    // Copying the prefix shortens the code more than it grows the aligned payload.
    movsd
    scasd                          // The fresh buffer already has a zero extended style.
    .if .Ldialog_inline_items
        movsb
        scasd
        inc edi                    // Skip the high byte of the count and the zero origin.
    .endif
    .if .Ldialog_inline_dimensions
        movsd
        scasd                      // Skip the default menu and class.
    .endif
    .if .Ldecode_count             // An empty dialog can be fully described by the inline header.
#endif
.Ldecode_dialog\@:
    xor eax, eax
    lodsb
#ifdef PICOCLICKER_XP
    test eax, eax
    jz .Lstyle_store\@              // Three zero words, including a shared ANSI terminator.
    cmp al, 246
    jb .Lstore_word\@
    cmp al, 254
    jae .Lescape_word\@
    sub al, 247
    jb .Lzero_pair\@              // Token 246 skips two zero words.
    ror al, 1                      // 0,3,4,6 restore the style bytes 0,0x81,2,3.
    mov ah, 0x50
.Lstyle_store\@:
    stosw
.Lzero_pair\@:
    scasd                          // Advance across two zero words in the fresh BSS buffer.
    jmp .Lnext_word\@
.Lescape_word\@:
#else
    cmp al, 253
    jne .Ldecode_word\@
    xor eax, eax                   // Emit the first of two consecutive zero words.
    stosw
    dec ecx
.Ldecode_word\@:
    cmp al, 254
    jb .Lstore_word\@
#endif
    cbw                            // 255 encodes the template word 0xffff.
    jne .Lstore_word\@
#ifdef PICOCLICKER_XP
    .if .Ldialog_literal >= 0
        mov ax, .Ldialog_literal
    .else
        lodsw
    .endif
#else
    lodsw
#endif
.Lstore_word\@:
    stosw
.Lnext_word\@:
    loop .Ldecode_dialog\@
#ifdef PICOCLICKER_XP
    .endif
#endif
.endm

#include "compact_loop.inc"
