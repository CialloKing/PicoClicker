#include "compact_cookie.h"
#include "resource.h"

.intel_syntax noprefix

.set .Lgeneration, 0
.set .Lselected_button, 4
.set .Lclosing, 5
.set .Ltimer, 8
.set .Lidle_status, 16
.set .Lclick_pair, 24
.set .Lmouse_flags, 20
.set .Linput_size, 40

// The dialog manager invokes this callback indirectly. Its address is taken here, outside C.
.section .gfids$y,"dr"
.symidx DialogProc

.text
.globl PicoClickerEntry
.def PicoClickerEntry
    .scl 2
    .type 32
.endef
.seh_proc PicoClickerEntry
PicoClickerEntry:
    push rbx
    .seh_pushreg rbx
    push rsi
    .seh_pushreg rsi
    push rdi
    .seh_pushreg rdi
    push rbp
    .seh_pushreg rbp
    push r12
    .seh_pushreg r12
    sub rsp, 112
    .seh_stackalloc 112
    .seh_endprologue

    // Center the IAT base so every call can use a signed-byte displacement.
    lea rbx, [rip + .Lmodern_iat_base]
    access_iat_cookie 0x8b, 0x4b   // MOV RCX, [RBX+disp8]
    jrcxz .Lbad_cookie
    movabs rax, INITIAL_COOKIE
    cmp rcx, rax
    jne .Linitialize
.Lbad_cookie:
    xor ecx, ecx
    mov cl, 6                      // FAST_FAIL_GS_COOKIE_INIT
    int 0x29
.Linitialize:
    // After the shadow space: fifth argument, drain counter, MSG, then the /GS cookie.
    xor rcx, rsp
    mov qword ptr [rsp + 96], rcx
    xor ecx, ecx
    lea rcx, [rcx - 4]             // Keep the DPI context sign-extended to pointer size.
    call_import SetProcessDpiAwarenessContext
#ifdef PICOCLICKER_WIDE_DIALOG
    lea rcx, [rip + __ImageBase]
    mov edx, IDD_MAIN
#else
    lea rdx, [rip + .Ldialog_template]
    lea rsi, [rip + .Ldialog_encoding]
    mov rdi, rdx
    decode_dialog                  // Leaves RCX zero to select the current module.
#endif
    lea rdi, [rip + picoRunData]
    lea rbp, [rsp + 48]
    xor r8d, r8d
    lea r9, [rip + DialogProc]
    mov qword ptr [rsp + 32], r8
    call_import CREATE_DIALOG_API
    xchg rax, rsi
    test rsi, rsi
    jnz .Lwait

    // Keep the exit paths near the wait and message tests so they can branch short.
    load_status_text ui_error
    jmp .Lshow_error
.Lwait_failed:
    call .Lcancel_timer
    load_status_text wait_error
.Lshow_error:
    mov rcx, rsi
    lea r8, [rip + DIALOG_TITLE]
    xor r9d, r9d
    mov r9b, 0x10                  // MB_ICONERROR
    call_import UI_API(MessageBox)
    xor esi, esi
    inc esi
    jmp .Lreturn
.Lquit:
    mov esi, dword ptr [rbp + 16]
    jmp .Lreturn
.Lclosed:
    xor esi, esi
.Lreturn:
    mov rcx, qword ptr [rsp + 96]
    xor rcx, rsp
    call .Lcheck_cookie
    mov ecx, esi
    call_import ExitProcess
    int3
.Lwait:
    mov ecx, dword ptr [rdi + .Lgeneration]
    mov r12d, ecx
    and ecx, 1
    lea rdx, [rdi + .Ltimer]
    or r8d, -1                     // INFINITE
    mov r9d, 0x1cff                // QS_ALLINPUT
    mov dword ptr [rsp + 32], 4    // MWMO_INPUTAVAILABLE
    call_import MsgWaitForMultipleObjectsEx
    inc eax
    jz .Lwait_failed               // WAIT_FAILED was -1
    dec eax
    jz .Lstart_drain               // WAIT_OBJECT_0
    and r12b, -2                   // This wakeup did not signal the timer.
.Lstart_drain:
    mov byte ptr [rsp + 40], 32
.Lpeek:
    mov rcx, rbp
    xor edx, edx
    xor r8d, r8d
    xor r9d, r9d
    lea eax, [rdx + 1]             // PM_REMOVE
    mov dword ptr [rsp + 32], eax
    call_import UI_API(PeekMessage)
    test eax, eax
    jz .Lcheck_tick
    cmp dword ptr [rbp + 8], 0x12  // WM_QUIT
    je .Lquit
#ifdef PICOCLICKER_WIDE_DIALOG
    mov rcx, rsi
    mov rdx, rbp
    call_import IsDialogMessageW
    test eax, eax
    jnz .Lnext_message
#endif
    mov rcx, rbp
    call_import TranslateMessage
    mov rcx, rbp
    call_import UI_API(DispatchMessage)
.Lnext_message:
    dec byte ptr [rsp + 40]
    jnz .Lpeek

.Lcheck_tick:
    cmp byte ptr [rdi + .Lclosing], 0
    jne .Lclosed
    // Queued stops and restarts invalidate the signal from the earlier timer generation.
    test r12b, 1
    jz .Lagain
    cmp r12d, dword ptr [rdi + .Lgeneration]
    je .Lclick
.Lagain:
    jmp .Lwait

.Lclick:
    // Win64 passes an eight-byte POINT by value. Reuse the now-idle MSG buffer.
    mov rcx, rbp
    call_import GetCursorPos
    xchg eax, ecx                  // The 32-bit write zero-extends the full BOOL for JRCXZ.
    jrcxz .Lagain
    mov rcx, qword ptr [rbp]
    call_import WindowFromPoint
    mov rcx, rax
    xor edx, edx
    mov dl, 2                      // GA_ROOT
    call_import GetAncestor
    cmp rax, rsi
    je .Lagain
    xor ecx, ecx
    mov cl, 2
    lea rdx, [rdi + .Lclick_pair]
    lea r8d, [rcx + .Linput_size - 2]
    call_import SendInput
    // Two submitted events give a count of 0, 1 or 2. Only 1 sets CF here.
    shr eax, 1
    jnz .Lagain
    jnc .Lclick_failed
    // Release the button if SendInput accepted only the press.
    lea ecx, [rax + 1]
    lea rdx, [rdi + .Lclick_pair + .Linput_size]
    lea r8d, [rcx + .Linput_size - 1]
    call_import SendInput
.Lclick_failed:
    call .Lcancel_timer
    call .Lshow_start
    load_status_text click_error
    call .Lstatus
    jmp .Lagain

.seh_endproc

.att_syntax prefix
