#include "compact_cookie.h"
#include "resource.h"

.intel_syntax noprefix

.set .Lgeneration, 0
.set .Lxp_flags, .Lgeneration      // XP uses window timers and needs only two state bits.
.set .Ltimer, 4
.set .Lxp_button, .Ltimer          // XP uses fixed timer IDs, so this slot can hold a DWORD.
.set .Lidle_status, 8
.set .Lclick_pair, 12
.set .Lmouse_flags, 16
.set .Linput_size, 28
.set .Lselected_button, 68
.set .Lclosing, 69
#ifdef PICOCLICKER_XP
// XP keeps the selected button in the timer slot and only needs the two INPUTs after it.
.set .Lxp_state_size, .Lclick_pair + 2 * .Linput_size
#endif

// The dialog manager calls this address, which the assembly builds from its RVA.
#ifndef PICOCLICKER_XP
.section .gfids$y,"dr"
.symidx "_DialogProc@16"
#endif

.text
.globl "_PicoClickerEntry@0"
.def "_PicoClickerEntry@0"
    .scl 2
    .type 32
.endef
"_PicoClickerEntry@0":
#ifdef PICOCLICKER_XP
    // Let the dialog manager own the queue so WM_TIMER drives clicks directly.
    .set .Lxp_entry_iat_offset, 0
#ifdef PICOCLICKER_XP_EXTREME
    // Using EAX for the null arguments and exit code compresses better.
#define XP_DIALOG_ZERO eax
#else
#define XP_DIALOG_ZERO ecx
    // Keep the stream and both entry imports within disp8 of one relocated pointer.
    .set .Lstream_iat_offset, .Ldialog_encoding - .Liat_text_begin - .Liat_text_size
    .if .Lstream_iat_offset < -128
        .set .Lxp_entry_iat_offset, .Lstream_iat_offset + 128
    .endif
    .byte 0xbb                     // MOV EBX,imm32 with an absolute fixup and an addend.
    .long .Lkernel_iat + .Lxp_entry_iat_offset
    mov edi, offset .Ldialog_template
    .byte 0x8d, 0x73, .Lstream_iat_offset - .Lxp_entry_iat_offset // LEA ESI,[EBX+disp8]
    // Save the template pointer and reuse ECX for the null arguments and decoder count.
#endif
    xor XP_DIALOG_ZERO, XP_DIALOG_ZERO
    push XP_DIALOG_ZERO
    .byte 0x68                     // PUSH imm32 with an absolute COFF fixup.
    .long "_DialogProc@16"
    push XP_DIALOG_ZERO
#ifdef PICOCLICKER_XP_EXTREME
    .byte 0x68
    .long .Ldialog_template
#else
    push edi
#endif
    push XP_DIALOG_ZERO           // All controls use built-in classes and inline text.
#ifndef PICOCLICKER_XP_EXTREME
    decode_dialog
#endif
#undef XP_DIALOG_ZERO
    call_import DialogBoxIndirectParamA, 0x53, .Lxp_entry_iat_offset
    neg eax                        // EndDialog returns 0; dialog creation failure returns -1.
    push eax
    call_import ExitProcess, 0x53, .Lxp_entry_iat_offset
#else
    // The entry and message loop share their module and IAT bases through ExitProcess.
    mov ebp, offset ___ImageBase
    lea ebx, [ebp + .Lkernel_iat@IMGREL]
    x86_cookie mov, eax
#ifdef PICOCLICKER_XP_LITE
    // XP leaves the cookie unset. Use the same four inputs as the x86 CRT,
    // along with the stack address, before creating either protected frame.
    cmp eax, INITIAL_COOKIE
    je .Lxp_cookie_seed
    test eax, 0xffff0000
    jnz .Linitialize
.Lxp_cookie_seed:
    xor eax, eax
    push eax
    push eax
    push esp
    call_import GetSystemTimeAsFileTime
    pop edi
    pop eax
    xor edi, eax
    call_import GetCurrentProcessId
    xor edi, eax
    call_import GetCurrentThreadId
    xor edi, eax
    xor eax, eax
    push eax
    push eax
    push esp
    call_import QueryPerformanceCounter
    xor edi, esp
    pop eax
    xor edi, eax
    pop eax
    xor eax, edi
    cmp eax, INITIAL_COOKIE
    jne .Lxp_cookie_bits
    inc eax
.Lxp_cookie_bits:
    test eax, 0xffff0000
    jnz .Lxp_cookie_ready
    // Preserve the low half's entropy and reserve a nonzero high half.
    or eax, 0x47110000
.Lxp_cookie_ready:
    mov dword ptr [___security_cookie], eax
#else
    test eax, eax
    jz .Lbad_cookie
    cmp eax, INITIAL_COOKIE
    jne .Linitialize
.Lbad_cookie:
#ifdef PICOCLICKER_XP
    push 13                        // ERROR_INVALID_DATA, supported by Windows XP.
    call_import ExitProcess
#else
    push 6                         // FAST_FAIL_GS_COOKIE_INIT
    pop ecx
    int 0x29
#endif
#endif
.Linitialize:
    sub esp, 40
    // Timer generation and drain counter, then MSG and the /GS cookie.
    xor eax, esp
    mov dword ptr [esp + 36], eax
#if !defined(PICOCLICKER_XP) && !defined(PICOCLICKER_XP_LITE)
    push -4                        // DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2
    call_import SetProcessDpiAwarenessContext
#endif
#ifdef PICOCLICKER_WIDE_DIALOG
    xor ecx, ecx
    mov edx, IDD_MAIN
#else
    lea edx, [ebp + .Ldialog_template@IMGREL]
    lea esi, [ebp + .Ldialog_encoding@IMGREL]
    mov edi, edx
    decode_dialog                  // Leaves ECX zero for the parameter and parent.
#endif
    lea eax, [ebp + "_DialogProc@16"@IMGREL]
    push ecx
    push eax
    push ecx
    push edx
    push ebp
    call_import CREATE_DIALOG_API
    xchg eax, esi
    test esi, esi
    jnz .Lstarted

    // Keep the exit paths near the wait and message tests so they can branch short.
    load_status_text ui_error
    jmp .Lshow_error
.Lwait_failed:
    xor edx, edx
    call .Lstop
    load_status_text wait_error
.Lshow_error:
    push 0x10                      // MB_ICONERROR
    // Force PUSH imm32: LLVM otherwise selects an unsupported imm8 relocation.
    .byte 0x68
    .long DIALOG_TITLE
    push edx
    push esi
    call_import UI_API(MessageBox)        // ExitProcess releases the dialog after the error.
    push 1
    pop esi
    jmp .Lreturn
.Lquit:
    mov esi, dword ptr [ebp + 8]
    jmp .Lreturn
.Lclosed:
    xor esi, esi
.Lreturn:
    mov ecx, dword ptr [esp + 36]
    xor ecx, esp
    call .Lcheck_cookie
    push esi
    call_import ExitProcess
    int3
.Lstarted:
    // After dialog creation EBP can hold MSG and leave HWND in the helper ABI.
    lea ebp, [esp + 8]
    mov edi, offset _picoRunData

.Lwait:
    mov eax, dword ptr [edi + .Lgeneration]
    mov dword ptr [esp], eax
    and eax, 1
    push 4                         // MWMO_INPUTAVAILABLE
#ifdef PICOCLICKER_XP_LITE
    push 0x4ff                     // XP's QS_ALLINPUT predates touch and pointer messages.
#else
    push 0x1cff                    // QS_ALLINPUT
#endif
    push -1                        // INFINITE
    lea edx, [edi + .Ltimer]
    push edx
    push eax
    call_import MsgWaitForMultipleObjectsEx
    inc eax
    jz .Lwait_failed               // WAIT_FAILED was -1
    dec eax
    jz .Lstart_drain               // WAIT_OBJECT_0
    // Clear the snapshot's active bit when this wait did not signal the timer.
    and byte ptr [esp], -2
.Lstart_drain:
    mov byte ptr [esp + 4], 32
.Lpeek:
    push 1                         // PM_REMOVE
    xor eax, eax
    push eax
    push eax
    push eax
    push ebp
    call_import UI_API(PeekMessage)
    test eax, eax
    jz .Lcheck_tick
    cmp dword ptr [ebp + 4], 0x12  // WM_QUIT
    je .Lquit
#ifdef PICOCLICKER_WIDE_DIALOG
    push ebp
    push esi
    call_import IsDialogMessageW
    test eax, eax
    jnz .Lnext_message
#endif
    push ebp
    call_import TranslateMessage
    push ebp
    call_import UI_API(DispatchMessage)
.Lnext_message:
    dec byte ptr [esp + 4]
    jnz .Lpeek

.Lcheck_tick:
    cmp byte ptr [edi + .Lclosing], 0
    jne .Lclosed
    // A stop or restart invalidates the signal from the earlier timer generation.
    mov eax, dword ptr [esp]
    test al, 1
    jz .Lagain
    cmp eax, dword ptr [edi + .Lgeneration]
    je .Lclick
.Lagain:
    jmp .Lwait

.Lclick:
    // The message queue is drained. Reuse its buffer for the POINT passed to Win32.
    push ebp
    call_import GetCursorPos
    test eax, eax
    jz .Lagain
    push dword ptr [ebp + 4]
    push dword ptr [ebp]
    call_import WindowFromPoint
    push 2                         // GA_ROOT
    push eax
    call_import GetAncestor
    // A press over the clicker's own window must not toggle its controls.
    cmp eax, esi
    je .Lagain
    lea eax, [edi + .Lclick_pair]
    push .Linput_size
    push eax
    push 2
    call_import SendInput
    // Two submitted events give a count of 0, 1 or 2. Only 1 sets CF here.
    shr eax, 1
    jnz .Lagain
    jnc .Lclick_failed
    // Release the button if SendInput accepted only the press.
    lea eax, [edi + .Lclick_pair + .Linput_size]
    push .Linput_size
    push eax
    push 1
    call_import SendInput
.Lclick_failed:
    load_status_text click_error
    call .Lstop
    jmp .Lagain
#endif

.att_syntax prefix
