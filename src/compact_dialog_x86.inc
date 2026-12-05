.intel_syntax noprefix

#ifdef PICOCLICKER_XP_EXTREME
// Absolute import calls free EBX to encode the state accesses for Crinkler.
#define CALLBACK_STATE ebx
#else
#define CALLBACK_STATE edi
#endif

#if defined(PICOCLICKER_XP) && !defined(PICOCLICKER_XP_EXTREME)
// Sharing the control ID pop reduces the aligned Legacy code footprint.
#define XP_STACK_TEXT_ID
#endif

#ifdef PICOCLICKER_XP
.set .Lclick_timer_id, 2
.set .Lrelease_timer_id, 3
#ifdef PICOCLICKER_XP_TINYIMPORT
// The original timer IDs as bit indices compress better with TinyImport.
#define XP_WPARAM edx
.set .Lclick_timer_bit, .Lclick_timer_id
.set .Lrelease_timer_bit, .Lrelease_timer_id
#else
// The normalized timer ID is both the state bit index and the JECXZ input.
#define XP_WPARAM ecx
.set .Lclick_timer_bit, 0
.set .Lrelease_timer_bit, .Lrelease_timer_id - .Lclick_timer_id
#endif
.set .Lclick_running, 1 << .Lclick_timer_bit
.set .Lhotkey_held, 1 << .Lrelease_timer_bit

// Legacy keeps the timer dispatch near the dispatcher for short jumps.
// Extreme lays out the same handlers for the compressed instruction stream.
.macro xp_close
.Lclosing_dialog:
    push eax
    push esi
    call_import EndDialog
    jmp .Ldialog_leave
.endm

.macro xp_command
.Lcommand:
    sub XP_WPARAM, IDC_LEFT
    cmp XP_WPARAM, IDC_TOGGLE - IDC_LEFT  // BN_CLICKED is zero; EAX stays zero for CDQ.
    je .Ltoggle_message
    ja .Lignored
    // The active click pair continues to use the selection captured at start.
    mov dword ptr [CALLBACK_STATE + .Lxp_button], XP_WPARAM
.endm

.macro xp_hotkey
.Lhotkey:
    .if ID_HOTKEY != 1
        .error "XP hotkey dispatch expects ID_HOTKEY to be 1"
    .endif
    dec XP_WPARAM
    jnz .Lignored
    cmp dword ptr [ebp + 48], 0x700000  // VK_F1 and no modifiers
    jne .Lignored
    bts dword ptr [CALLBACK_STATE + .Lxp_flags], .Lrelease_timer_bit
    jc .Ldialog_leave
.Ltoggle_message:
    jmp .Ltoggle
.endm

.macro xp_timer_dispatch
.Lclick_timer_dispatch:
#ifdef PICOCLICKER_XP_TINYIMPORT
    lea ecx, [edx - .Lclick_timer_id]
#elif defined(PICOCLICKER_XP_EXTREME)
    sub ecx, .Lclick_timer_id       // Crinkler favors this form with regular imports.
#else
    .if .Lclick_timer_id != 2
        .error "XP Legacy normalizes timer ID 2 with two one-byte decrements"
    .endif
    dec ecx
    dec ecx
#endif
    cmp ecx, .Lrelease_timer_id - .Lclick_timer_id
    ja .Lignored
    // Ignore queued clicks after KillTimer, and poll F1 only while latched.
    bt dword ptr [CALLBACK_STATE + .Lxp_flags], XP_WPARAM
    jnc .Ldialog_leave
    jecxz .Lclick_timer
    push 0x70                      // VK_F1
    call_import GetAsyncKeyState
    test ah, ah                    // The sign bit of the returned SHORT means held.
    js .Ldialog_leave
    and byte ptr [CALLBACK_STATE + .Lxp_flags], ~.Lhotkey_held & 0xff
.endm

#endif

#ifdef PICOCLICKER_XP_EXTREME
// The callback has its own entry point and can be reordered by Crinkler.
.section .text$callback,"xr"
#else
.text
#if !defined(PICOCLICKER_XP) && !defined(PICOCLICKER_XP_LITE)
.p2align 4
#endif
#endif
.globl "_DialogProc@16"
.def "_DialogProc@16"
    .scl 2
    .type 32
.endef
"_DialogProc@16":
#ifdef PICOCLICKER_XP
    // The frame shares the window, state and IAT across all handled messages.
    xor eax, eax                    // POPAD restores the unhandled result on both exits.
    pushad
    mov ebp, esp
    mov esi, dword ptr [ebp + 36]
    mov eax, dword ptr [ebp + 40]
    mov XP_WPARAM, dword ptr [ebp + 44] // Keep wParam for the three message paths that use it.
#ifdef PICOCLICKER_XP_EXTREME
    mov XP_EXTREME_TEXT_BASE, offset .Lxp_text_base
#else
    mov ebx, offset .Lxp_iat_base
#endif
    mov CALLBACK_STATE, offset _picoRunData
    cmp eax, 0x312                 // WM_HOTKEY
    je .Lhotkey
    sub eax, 0x10                  // WM_CLOSE also supplies zero for EndDialog.
    je .Lclosing_dialog
    // WM_INITDIALOG - WM_CLOSE is 0x100. Compare the full message in both encodings.
#ifdef PICOCLICKER_XP_EXTREME
    sub eax, 0x100                 // This encoding compresses better with the state accesses.
#else
    dec ah
    test eax, eax
#endif
    jz .Ldialog_initialize
    dec eax
    jz .Lcommand
    dec eax                        // WM_TIMER is two past WM_COMMAND.
    dec eax
    jz .Lclick_timer_dispatch
.Lignored:
    popad
    jmp .Lreturn_dialog
#ifdef PICOCLICKER_XP_EXTREME
    xp_hotkey
#else
    xp_close
    xp_timer_dispatch
    jmp .Ldialog_leave
#endif
.Ldialog_initialize:
#else
    // One state address serves the leaf writes and the framed callback paths.
    mov edx, offset _picoRunData
    mov eax, dword ptr [esp + 8]
    cmp eax, 0x312                 // WM_HOTKEY
    je .Lhotkey
    cmp eax, 0x10                  // WM_CLOSE
    je .Lclosing_dialog
    cmp eax, 2                     // WM_DESTROY
    je .Lclosing_dialog
    sub eax, 0x110                 // WM_INITDIALOG and WM_COMMAND are consecutive.
    jz .Ldialog_enter
    dec eax
    jz .Lcommand
#ifdef PICOCLICKER_XP_LITE
    dec eax
    dec eax
    jz .Lhotkey_release            // WM_TIMER is two past WM_COMMAND.
#endif
.Lignored:
    xor eax, eax
    ret 16
#ifdef PICOCLICKER_XP_LITE
.Lhotkey_release:
    cmp dword ptr [esp + 12], ID_HOTKEY_RELEASE_TIMER
    jne .Lignored
    test byte ptr [edx + .Lselected_button], 1
    jz .Lignored
    push edx
    push 0x70                      // VK_F1
    call dword ptr ["__imp__GetAsyncKeyState@4"]
    pop edx
    test ah, ah
    js .Lignored
    mov byte ptr [edx + .Lselected_button], 0
    jmp .Lhandled
#endif
.Lclosing_dialog:
    // The custom loop exits after this callback returns.
    mov byte ptr [edx + .Lclosing], 1
    jmp .Lhandled
.Lcommand:
    mov eax, dword ptr [esp + 12]
#ifdef PICOCLICKER_WIDE_DIALOG
    cmp eax, IDC_TOGGLE              // BN_CLICKED is zero.
    je .Ltoggle_message
    cmp ax, 2                      // IDCANCEL from IsDialogMessageW (Esc).
    je .Lclosing_dialog
    jmp .Lignored
#else
    sub eax, IDC_LEFT
    cmp eax, IDC_TOGGLE - IDC_LEFT  // BN_CLICKED is zero.
    je .Ltoggle_message
    ja .Lignored
    // The active click pair continues to use the selection captured at start.
    mov byte ptr [edx + .Lselected_button], al
#endif
.Lhandled:
    push 1
    pop eax
    ret 16
.Lhotkey:
    cmp dword ptr [esp + 12], ID_HOTKEY
    jne .Lignored
    cmp dword ptr [esp + 16], 0x700000  // VK_F1 and no modifiers
    jne .Lignored
#ifdef PICOCLICKER_XP_LITE
    // Wide dialogs read the radio controls, leaving this state byte for F1.
    bts dword ptr [edx + .Lselected_button], 0
    jc .Lhandled
#endif
.Ltoggle_message:
    mov al, 1
.Ldialog_enter:
    // Win32 can invoke the callback without Run's register state. Establish a fresh context.
    pushad
    mov esi, dword ptr [esp + 36]
    mov ebx, offset .Lkernel_iat
    mov edi, edx
    cmp al, 1
    je .Ltoggle_message_body
#endif

    // WM_INITDIALOG reaches this path with EAX zero.
    push eax
    push 1                         // BST_CHECKED
    mov al, 0xf1                   // BM_SETCHECK
    push eax
    push IDC_LEFT
    push esi
    call_import UI_API(SendDlgItemMessage)
#ifdef PICOCLICKER_XP
    push eax                       // BM_SETCHECK always returns zero.
    push 20
    push .Lrelease_timer_id
    push esi
    call_import SetTimer
    xchg eax, ecx
    jecxz .Lhotkey_unavailable
#endif
    push 0x70                      // VK_F1
#if defined(PICOCLICKER_XP) || defined(PICOCLICKER_XP_LITE)
    push 0                         // XP does not support MOD_NOREPEAT.
#else
    push 0x4000                    // MOD_NOREPEAT
#endif
    push ID_HOTKEY
    push esi
    call_import RegisterHotKey
#ifdef PICOCLICKER_XP
#ifdef PICOCLICKER_XP_EXTREME
    load_status_text f1
    test eax, eax
    jnz .Lsave_idle
.Lhotkey_unavailable:
    load_status_text busy
#else
    xchg eax, ecx
.Lhotkey_unavailable:
    // Both failure paths have ECX zero. One relocated address serves both strings.
    mov edx, offset .Lbusy
    jecxz .Lsave_idle
    add edx, .Lhotkey_status_offset
#endif
#elif defined(PICOCLICKER_XP_LITE)
    test eax, eax
    jz .Lhotkey_busy
    push 0
    push 20
    push ID_HOTKEY_RELEASE_TIMER
    push esi
    call_import SetTimer
    test eax, eax
    jnz .Lhotkey_ready
    push ID_HOTKEY
    push esi
    call_import UnregisterHotKey
.Lhotkey_busy:
    load_status_text busy
    jmp .Lsave_idle
.Lhotkey_ready:
    load_status_text f1
#else
    load_status_text busy
    test eax, eax
    jz .Lsave_idle
    load_status_text f1
#endif
.Lsave_idle:
    mov dword ptr [CALLBACK_STATE + .Lidle_status], edx
#ifdef PICOCLICKER_XP
    jmp .Lstatus
#ifdef PICOCLICKER_XP_EXTREME
    xp_close
    xp_command
    jmp .Ldialog_leave
    xp_timer_dispatch
#else
    xp_hotkey
    xp_command
#endif
.Ldialog_leave:
    mov esp, ebp                   // Also drops the POINT if GetCursorPos failed.
    popad
    inc eax
.Lreturn_dialog:
    ret 16
#else
    call .Lstatus
    jmp .Ldialog_leave
.Ltoggle_message_body:
    call .Ltoggle
.Ldialog_leave:
    popad
    jmp .Lhandled
#endif
#ifdef PICOCLICKER_XP
.Lclick_timer:
    push eax                       // Reserve the two DWORDs of the POINT.
    push eax
    push esp
    call_import GetCursorPos
    // Both APIs use the same POINT layout. WindowFromPoint pops it by value.
    xchg eax, ecx
    jecxz .Ldialog_leave
    call_import WindowFromPoint
    push 2                         // GA_ROOT
    push eax
    call_import GetAncestor
    cmp eax, esi
    je .Ldialog_leave
    lea eax, [CALLBACK_STATE + .Lclick_pair]
    push .Linput_size
    push eax
    push 2
    call_import SendInput
    dec eax                        // SendInput reports at most the two submitted events.
    jg .Ldialog_leave
    js .Lclick_timer_failed
    // Only the press was sent. Submit the release on its own.
    lea ecx, [CALLBACK_STATE + .Lclick_pair + .Linput_size]
    push .Linput_size
    push ecx
    push 1
    call_import SendInput
.Lclick_timer_failed:
    load_status_text click_error
#endif
// The helpers reuse the callback's window, state and import or text base.
.Lstop:
#ifdef PICOCLICKER_XP
    // Both XP callers supply a status and stop a running click timer.
    and byte ptr [CALLBACK_STATE + .Lxp_flags], ~.Lclick_running & 0xff
    push edx
    push .Lclick_timer_id
    push esi
    call_import KillTimer
#else
    test byte ptr [edi + .Lgeneration], 1
    jz .Lafter_cancel
    inc dword ptr [edi + .Lgeneration]
    push edx
    push dword ptr [edi + .Ltimer]
    call_import CancelWaitableTimer
    pop edx
.Lafter_cancel:
    test edx, edx
    jne .Lshow_start
    ret
#endif

#ifdef PICOCLICKER_WIDE_DIALOG
.Lread_button:
    // Read the actual radio state so keyboard and programmatic selection work too.
    xor eax, eax
    push eax
    push eax
    mov al, 0xf0                   // BM_GETCHECK
    push eax
    push ecx
    push esi
    call_import SendDlgItemMessageW
    ret

.Lshow_start:
    xor eax, eax
    jmp .Ltoggle_label
.Lshow_stop:
    push 1
    pop eax
.Ltoggle_label:
    push edx
    push edi
    push ebp
    mov edi, eax
    push IDC_INTERVAL
    pop ebp
.Llock_control:
    // The interval and radio IDs are contiguous. Leave Stop available.
    push ebp
    push esi
    call_import GetDlgItem
    mov ecx, edi
    xor ecx, 1                     // Enable only while stopped.
    push ecx
    push eax
    call_import EnableWindow
    inc ebp
    cmp ebp, IDC_RIGHT + 1
    jne .Llock_control
    load_status_text start
    test edi, edi
    jz .Lset_toggle
    load_status_text stop
.Lset_toggle:
    push IDC_TOGGLE
    pop ecx
    call .Lset_text
    pop ebp
    pop edi
    pop edx
#else
.Lshow_start:
#ifdef PICOCLICKER_XP
    // KillTimer and the text update share the saved copy of the status pointer.
    load_status_text start
#else
    push edx
    .set .Lstart_disp, .Lstart - .Liat_text_begin - .Liat_text_size + .Lcookie_disp
    .if .Lstart_disp >= -128 && .Lstart_disp <= 127
        load_status_text start
    .else
        // A longer template can put Start beyond the short displacement.
        mov edx, offset .Lstart
    .endif
    jmp .Ltoggle_label
.Lshow_stop:
    push edx
    mov edx, offset .Lstop_label
#endif
.Ltoggle_label:
    push IDC_TOGGLE
#ifndef XP_STACK_TEXT_ID
    pop ecx
#endif
#ifdef PICOCLICKER_XP
    jmp .Lset_text
.Ltimer_failed:
    load_status_text timer_error
#else
    call .Lset_text
    pop edx
#endif
#endif
.Lstatus:
    push IDC_STATUS
#ifndef XP_STACK_TEXT_ID
    pop ecx
#endif
.Lset_text:
#ifdef XP_STACK_TEXT_ID
    pop ecx                        // Both XP text paths put their control ID on the stack.
#endif
    push edx
#ifdef PICOCLICKER_XP
    push eax                       // WM_SETTEXT does not use wParam.
#else
    push 0
#endif
    push 0x0c                      // WM_SETTEXT
    push ecx
    push esi
    call_import UI_API(SendDlgItemMessage)
#ifdef PICOCLICKER_XP
    // Only the button label path has a second text pointer saved on the frame.
    cmp esp, ebp
    je .Ldialog_leave
    pop edx
    jmp .Lstatus
#else
    ret
#endif

#ifdef PICOCLICKER_XP
.Lbad_interval:
    load_status_text interval
    jmp .Lstatus
#endif
.Ltoggle:
#ifdef PICOCLICKER_XP
    test byte ptr [CALLBACK_STATE + .Lxp_flags], .Lclick_running
#else
    test byte ptr [edi + .Lgeneration], 1
#endif
    jz .Lread_interval
    mov edx, dword ptr [CALLBACK_STATE + .Lidle_status]
    jmp .Lstop
.Lread_interval:
    // Each start captures the interval and button; edits only affect the next start.
#ifdef PICOCLICKER_XP
    cdq                            // The command index and WM_HOTKEY are both positive.
    push edx                       // Unsigned decimal input.
    push edx                       // A zero result is rejected by the range check.
    push IDC_INTERVAL
    push esi
    call_import GetDlgItemInt
    dec eax                        // Reject zero and values above 60000 together.
    cmp eax, 59999
    ja .Lbad_interval
    inc eax
    push 0
    push eax
    push .Lclick_timer_id
    push esi
    call_import SetTimer
    xchg eax, ecx
    jecxz .Ltimer_failed
#else
    sub esp, .Ledit_space + 4
    // Keep the edit text on the protected frame and the parsed period in EBP.
    x86_cookie mov, eax
    xor eax, esp
    mov dword ptr [esp + .Ledit_space], eax
    push esp                       // PUSH saves the buffer address before moving ESP.
    push 7                         // Read a sixth character to detect truncation.
    push 0x0d                      // WM_GETTEXT
    push IDC_INTERVAL
    push esi
    call_import UI_API(SendDlgItemMessage)
    xchg eax, ecx                  // Move the length straight into the LOOP counter.
    jecxz .Lbad_interval
    cmp ecx, 5
    ja .Lbad_interval
    xor eax, eax
    mov ebp, esp
.Ldigit:
    movzx edx, EDIT_UNIT ptr [ebp]
    sub edx, '0'
    cmp edx, 9
    ja .Lbad_interval
    imul eax, eax, 10
    add eax, edx
    NEXT_DIGIT(ebp)
    loop .Ldigit                   // ECX is the validated character count.
    dec eax                        // One unsigned range check rejects both zero and values over 60000.
    cmp eax, 59999
    ja .Lbad_interval
    inc eax
    xchg eax, ebp
    mov eax, dword ptr [edi + .Ltimer]
    test eax, eax
    jne .Lstart_timer
#ifdef PICOCLICKER_XP_LITE
    push eax
    push eax
    push eax
    call_import CreateWaitableTimerW
#else
    push 0x100002                  // SYNCHRONIZE | TIMER_MODIFY_STATE
    push 2                         // CREATE_WAITABLE_TIMER_HIGH_RESOLUTION
    push eax                       // Reuse the zero handle for both optional arguments.
    push eax
    call_import UI_API(CreateWaitableTimerEx)
#endif
    mov dword ptr [edi + .Ltimer], eax
    test eax, eax
    jnz .Lstart_timer

    // Keep parse and timer failures beside the shared status and cookie check.
.Ltimer_failed:
    load_status_text timer_error
    jmp .Ltoggle_status
.Lbad_interval:
    load_status_text interval
.Ltoggle_status:
    call .Lstatus
.Ltoggle_return:
    mov ecx, dword ptr [esp + .Ledit_space]
    xor ecx, esp
    call .Lcheck_cookie
    add esp, .Ledit_space + 4
    ret
.Lstart_timer:
    imul eax, ebp, -10000          // A negative due time is relative.
    cdq
    push edx
    push eax
    mov eax, esp
    inc edx                        // The due time is negative, so its sign word was -1.
    push edx
    push edx
    push edx
    push ebp
    push eax
    push dword ptr [edi + .Ltimer]
    call_import SetWaitableTimer
    add esp, 8
    xchg eax, ecx
    jecxz .Ltimer_failed
#endif

#ifdef PICOCLICKER_WIDE_DIALOG
    push IDC_MIDDLE
    pop ecx
    call .Lread_button
    cmp eax, 1                     // BST_CHECKED
    push 32                        // MOUSEEVENTF_MIDDLEDOWN
    pop eax
    je .Lsave_button
    push IDC_RIGHT
    pop ecx
    call .Lread_button
    cmp eax, 1
    push 2                         // Left is the default if neither radio is checked.
    pop eax
    jne .Lsave_button
    mov al, 8                      // MOUSEEVENTF_RIGHTDOWN
.Lsave_button:
#else
#ifdef PICOCLICKER_XP
    mov eax, dword ptr [CALLBACK_STATE + .Lxp_button]
#else
    movzx eax, byte ptr [edi + .Lselected_button]
#endif
    load_button_flags
#endif
#ifdef PICOCLICKER_XP_TINYIMPORT
    // The INPUTs start zeroed, so only the low byte needs to change.
    // Crinkler favors these stores with TinyImport.
    mov byte ptr [CALLBACK_STATE + .Lclick_pair + .Lmouse_flags], al
    add eax, eax
    mov byte ptr [CALLBACK_STATE + .Lclick_pair + .Linput_size + .Lmouse_flags], al
#else
    mov dword ptr [CALLBACK_STATE + .Lclick_pair + .Lmouse_flags], eax
#ifdef PICOCLICKER_XP_EXTREME
    add al, al                     // The largest release flag is 64. This encoding compresses better.
#else
    add eax, eax                   // The release flag follows its press flag.
#endif
    mov dword ptr [CALLBACK_STATE + .Lclick_pair + .Linput_size + .Lmouse_flags], eax
#endif
#ifdef PICOCLICKER_XP
#ifdef PICOCLICKER_XP_EXTREME
    bts dword ptr [CALLBACK_STATE + .Lxp_flags], .Lclick_timer_bit
#else
    or byte ptr [edi + .Lxp_flags], .Lclick_running
#endif
    load_status_text on
    push edx
    load_status_text stop_text
    jmp .Ltoggle_label
#else
    inc dword ptr [edi + .Lgeneration]
    load_status_text on
    call .Lshow_stop
    jmp .Ltoggle_return
#endif


.att_syntax prefix
#undef CALLBACK_STATE
#undef XP_STACK_TEXT_ID
#undef XP_WPARAM
