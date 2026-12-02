.intel_syntax noprefix

#ifdef PICOCLICKER_XP
// The timer IDs also select the two timer paths in the shared callback frame.
.set .Lclick_timer_id, 2
.set .Lrelease_timer_id, 3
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
    cmp eax, 0x113                 // XP uses a timer to detect F1 release.
    je .Lclick_timer_dispatch
#endif
    cmp eax, 0x10                  // WM_CLOSE
    je .Lclosing_dialog
#ifndef PICOCLICKER_XP
    cmp eax, 2                     // WM_DESTROY
    je .Lclosing_dialog
#endif
    sub eax, 0x110                 // WM_INITDIALOG and WM_COMMAND are consecutive.
    jz .Ldialog_enter
    dec eax
    jz .Lcommand
.Lignored:
    xor eax, eax
    ret 16
.Lclosing_dialog:
#ifdef PICOCLICKER_XP
    // EndDialog starts teardown. Call through the IAT without changing saved registers.
    push 0
    push dword ptr [esp + 8]
    call dword ptr ["__imp__EndDialog@8"]
#else
    // The custom loop exits after this callback returns.
    mov byte ptr [edx + .Lclosing], 1
#endif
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
#ifdef PICOCLICKER_XP
.Lclick_timer_dispatch:
    mov eax, dword ptr [esp + 12]
    cmp eax, .Lclick_timer_id
    je .Lcheck_click_timer
    cmp eax, .Lrelease_timer_id
    jne .Lignored
    cmp byte ptr [edx + .Lhotkey_down], 0
    je .Lhandled
    jmp .Ldialog_enter
.Lcheck_click_timer:
    // KillTimer leaves any WM_TIMER already in the queue.
    test byte ptr [edx + .Lgeneration], 1
    jz .Lhandled
    jmp .Ldialog_enter
#endif
.Lhotkey:
    cmp dword ptr [esp + 12], ID_HOTKEY
    jne .Lignored
    cmp dword ptr [esp + 16], 0x700000  // VK_F1 and no modifiers
    jne .Lignored
#ifdef PICOCLICKER_XP
    cmp byte ptr [edx + .Lhotkey_down], 0
    jne .Lhandled
    mov byte ptr [edx + .Lhotkey_down], 1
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
#ifdef PICOCLICKER_XP
    ja .Ltimer_message_body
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
    push 0
    push 20
    push .Lrelease_timer_id
    push esi
    call_import SetTimer
    test eax, eax
    jz .Lhotkey_busy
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
    test eax, eax
    jz .Lhotkey_busy
    load_status_text f1
    jmp .Lsave_idle
.Lhotkey_busy:
    load_status_text busy
#else
    load_status_text busy
    test eax, eax
    jz .Lsave_idle
    load_status_text f1
#endif
.Lsave_idle:
    mov dword ptr [edi + .Lidle_status], edx
    call .Lstatus
    jmp .Ldialog_leave
.Ltoggle_message_body:
    call .Ltoggle
.Ldialog_leave:
    popad
    jmp .Lhandled
#ifdef PICOCLICKER_XP
.Ltimer_message_body:
    cmp al, .Lclick_timer_id
    je .Lclick_timer
    push 0x70                      // VK_F1
    call_import GetAsyncKeyState
    test ah, ah                    // The sign bit of the returned SHORT means held.
    js .Ldialog_leave
    mov byte ptr [edi + .Lhotkey_down], 0
    jmp .Ldialog_leave
.Lclick_timer:
    sub esp, 8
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
    call .Lstop
    jmp .Ldialog_leave
.Lcursor_failed:
    add esp, 8
    jmp .Ldialog_leave
#endif
// The helpers share ESI (HWND), EDI (state) and EBX (IAT).
.Lstop:
    test byte ptr [edi + .Lgeneration], 1
    jz .Lafter_cancel
    inc dword ptr [edi + .Lgeneration]
    push edx
#ifdef PICOCLICKER_XP
    push .Lclick_timer_id
    push esi
    call_import KillTimer
#else
    push dword ptr [edi + .Ltimer]
    call_import CancelWaitableTimer
#endif
    pop edx
.Lafter_cancel:
    test edx, edx
    jne .Lshow_start
    ret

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
    push edx
    mov edx, offset .Lstart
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
    test byte ptr [edi + .Lgeneration], 1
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
    movzx eax, byte ptr [edi + .Lselected_button]
    load_button_flags
#endif
    mov dword ptr [edi + .Lclick_pair + .Lmouse_flags], eax
    add eax, eax                   // The release flag follows its press flag.
    mov dword ptr [edi + .Lclick_pair + .Linput_size + .Lmouse_flags], eax
    inc dword ptr [edi + .Lgeneration]
    load_status_text on
#ifdef PICOCLICKER_XP
    jmp .Lshow_stop
#else
    call .Lshow_stop
    jmp .Ltoggle_return
#endif


.att_syntax prefix
