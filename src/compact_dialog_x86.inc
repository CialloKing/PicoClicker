.intel_syntax noprefix

#ifdef PICOCLICKER_XP
// The IDs double as bit indexes so one BT gates both WM_TIMER paths.
.set .Lclick_timer_id, 2
.set .Lrelease_timer_id, 3
.set .Lclose_selector, .Lrelease_timer_id + 1
.set .Lclick_running, 1 << .Lclick_timer_id
.set .Lhotkey_held, 1 << .Lrelease_timer_id
#endif

.text
#ifndef PICOCLICKER_XP
.p2align 4
#endif
.globl "_DialogProc@16"
.def "_DialogProc@16"
    .scl 2
    .type 32
.endef
"_DialogProc@16":
    // One state address serves the leaf writes and the framed callback paths.
    mov edx, offset _picoRunData
    mov eax, dword ptr [esp + 8]
    cmp eax, 0x312                 // WM_HOTKEY
    je .Lhotkey
#ifdef PICOCLICKER_XP
    sub eax, 0x10                  // WM_CLOSE also supplies zero for EndDialog.
#else
    cmp eax, 0x10                  // WM_CLOSE
#endif
    je .Lclosing_dialog
#ifdef PICOCLICKER_XP
    sub eax, 0x100                 // WM_INITDIALOG - WM_CLOSE
#else
    cmp eax, 2                     // WM_DESTROY
    je .Lclosing_dialog
    sub eax, 0x110                 // WM_INITDIALOG and WM_COMMAND are consecutive.
#endif
    jz .Ldialog_enter
    dec eax
    jz .Lcommand
#ifdef PICOCLICKER_XP
    dec eax                        // WM_TIMER is two past WM_COMMAND.
    dec eax
    jz .Lclick_timer_dispatch
#endif
.Lignored:
    xor eax, eax
#ifdef PICOCLICKER_XP
    jmp .Ldialog_return
#else
    ret 16
#endif
.Lclosing_dialog:
#ifdef PICOCLICKER_XP
    mov al, .Lclose_selector
    jmp .Ldialog_enter
#else
    // The custom loop exits after this callback returns.
    mov byte ptr [edx + .Lclosing], 1
    jmp .Lhandled
#endif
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
#ifdef PICOCLICKER_XP
    mov dword ptr [edx + .Lxp_button], eax
#else
    mov byte ptr [edx + .Lselected_button], al
#endif
#endif
.Lhandled:
#ifdef PICOCLICKER_XP
    mov al, 1                      // Only WM_INITDIALOG needs exactly TRUE, and its EAX was zero.
#else
    push 1
    pop eax
#endif
.Ldialog_return:
    ret 16
#ifdef PICOCLICKER_XP
.Lclick_timer_dispatch:
    mov eax, dword ptr [esp + 12]
    lea ecx, [eax - .Lclick_timer_id]
    cmp ecx, .Lrelease_timer_id - .Lclick_timer_id
    ja .Lignored
    // Ignore queued clicks after KillTimer, and poll F1 only while latched.
    bt dword ptr [edx + .Lxp_flags], eax
    jc .Ldialog_enter
    jmp .Lhandled
#endif
.Lhotkey:
    cmp dword ptr [esp + 12], ID_HOTKEY
    jne .Lignored
    cmp dword ptr [esp + 16], 0x700000  // VK_F1 and no modifiers
    jne .Lignored
#ifdef PICOCLICKER_XP
    // BTS latches F1 and reports the previous state in the carry flag.
    bts dword ptr [edx + .Lxp_flags], .Lrelease_timer_id
    jc .Lhandled
#endif
.Ltoggle_message:
    mov al, 1
.Ldialog_enter:
    // Win32 can invoke the callback without Run's register state. Establish a fresh context.
    pushad
    mov esi, dword ptr [esp + 36]
#ifdef PICOCLICKER_XP
    mov ebx, offset .Lxp_iat_base
#else
    mov ebx, offset .Lkernel_iat
#endif
    mov edi, edx
    cmp al, 1
#ifdef PICOCLICKER_XP
    je .Ltoggle
#else
    je .Ltoggle_message_body
#endif
#ifdef PICOCLICKER_XP
    ja .Ltimer_or_close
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
    test eax, eax
    jz .Linitial_status
#endif
    push 0x70                      // VK_F1
#ifdef PICOCLICKER_XP
    push 0                         // XP does not support MOD_NOREPEAT.
#else
    push 0x4000                    // MOD_NOREPEAT
#endif
    push ID_HOTKEY
    push esi
    call_import RegisterHotKey
#ifdef PICOCLICKER_XP
.Linitial_status:
#endif
    load_status_text busy
    test eax, eax
    jz .Lsave_idle
    load_status_text f1
.Lsave_idle:
    mov dword ptr [edi + .Lidle_status], edx
#ifdef PICOCLICKER_XP
    jmp .Lstatus
.Lclose_message_body:
    // Use the callback's IAT base so EndDialog needs no separate address fixup.
    push 0
    push esi
    call_import EndDialog
.Ldialog_leave:
    popad
    jmp .Lhandled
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
.Ltimer_or_close:
    cmp al, .Lrelease_timer_id
    jb .Lclick_timer
    ja .Lclose_message_body
    push 0x70                      // VK_F1
    call_import GetAsyncKeyState
    test ah, ah                    // The sign bit of the returned SHORT means held.
    js .Ldialog_leave
    and byte ptr [edi + .Lxp_flags], ~.Lhotkey_held & 0xff
    jmp .Ldialog_leave
.Lcursor_failed:
    // Discard the unused POINT through a volatile register.
    pop ecx
    pop ecx
    jmp .Ldialog_leave
.Lclick_timer:
    push eax                       // Reserve the two DWORDs of the POINT.
    push eax
    push esp
    call_import GetCursorPos
    // Both APIs use the same POINT layout. WindowFromPoint pops it by value.
    test eax, eax
    jz .Lcursor_failed
    call_import WindowFromPoint
    push 2                         // GA_ROOT
    push eax
    call_import GetAncestor
    cmp eax, esi
    je .Ldialog_leave
    lea eax, [edi + .Lclick_pair]
    push .Linput_size
    push eax
    push 2
    call_import SendInput
    shr eax, 1
    jnz .Ldialog_leave
    jnc .Lclick_timer_failed
    lea eax, [edi + .Lclick_pair + .Linput_size]
    push .Linput_size
    push eax
    push 1
    call_import SendInput
.Lclick_timer_failed:
    load_status_text click_error
#endif
// The helpers share ESI (HWND), EDI (state) and EBX (IAT).
.Lstop:
#ifdef PICOCLICKER_XP
    // Both XP callers supply a status and stop a running click timer.
    and byte ptr [edi + .Lxp_flags], ~.Lclick_running & 0xff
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
    mov edx, offset .Lstart
#endif
    jmp .Ltoggle_label
.Lshow_stop:
    push edx
#ifdef PICOCLICKER_XP
    load_status_text stop_text
#else
    mov edx, offset .Lstop_label
#endif
.Ltoggle_label:
    push IDC_TOGGLE
    pop ecx
    call .Lset_text
    pop edx
#endif
.Lstatus:
    push IDC_STATUS
    pop ecx
#ifdef PICOCLICKER_XP
    // Every XP status update ends the current callback.
    call .Lset_text
    jmp .Ldialog_leave
#endif
.Lset_text:
    push edx
    push 0
    push 0x0c                      // WM_SETTEXT
    push ecx
    push esi
    call_import UI_API(SendDlgItemMessage)
    ret

#ifdef PICOCLICKER_XP
.Ltimer_failed:
    load_status_text timer_error
    jmp .Lstatus
.Lbad_interval:
    load_status_text interval
    jmp .Lstatus
#endif
.Ltoggle:
#ifdef PICOCLICKER_XP
    test byte ptr [edi + .Lxp_flags], .Lclick_running
#else
    test byte ptr [edi + .Lgeneration], 1
#endif
    jz .Lread_interval
    mov edx, dword ptr [edi + .Lidle_status]
    jmp .Lstop
.Lread_interval:
    // Each start captures the interval and button; edits only affect the next start.
#ifdef PICOCLICKER_XP
    xor eax, eax
    push eax                       // Unsigned decimal input.
    push eax                       // A zero result is rejected by the range check.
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
    test eax, eax
    jz .Ltimer_failed
#else
    sub esp, .Ledit_space + 4
    // Keep the edit text on the protected frame and the parsed period in EBP.
    mov eax, dword ptr [ebx + .Lcookie_disp]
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
    push 0x100002                  // SYNCHRONIZE | TIMER_MODIFY_STATE
    push 2                         // CREATE_WAITABLE_TIMER_HIGH_RESOLUTION
    push eax                       // Reuse the zero handle for both optional arguments.
    push eax
    call_import UI_API(CreateWaitableTimerEx)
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
    mov edx, esp
    xor eax, eax
    push eax
    push eax
    push eax
    push ebp
    push edx
    push dword ptr [edi + .Ltimer]
    call_import SetWaitableTimer
    add esp, 8
    test eax, eax
    jz .Ltimer_failed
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
    mov eax, dword ptr [edi + .Lxp_button]
#else
    movzx eax, byte ptr [edi + .Lselected_button]
#endif
    load_button_flags
#endif
    mov dword ptr [edi + .Lclick_pair + .Lmouse_flags], eax
    add eax, eax                   // The release flag follows its press flag.
    mov dword ptr [edi + .Lclick_pair + .Linput_size + .Lmouse_flags], eax
#ifdef PICOCLICKER_XP
    or byte ptr [edi + .Lxp_flags], .Lclick_running
    load_status_text on
    jmp .Lshow_stop
#else
    inc dword ptr [edi + .Lgeneration]
    load_status_text on
    call .Lshow_stop
    jmp .Ltoggle_return
#endif


.att_syntax prefix
