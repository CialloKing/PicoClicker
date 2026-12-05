.intel_syntax noprefix
.text
.p2align 4
.globl DialogProc
.def DialogProc
    .scl 2
    .type 32
.endef
DialogProc:
    cmp edx, 0x312                 // WM_HOTKEY
    je .Lhotkey
    sub edx, 2                     // WM_DESTROY
    je .Lclosing_dialog
    sub edx, 0x10 - 2              // WM_CLOSE
    je .Lclosing_dialog
    dec dh                        // WM_INITDIALOG is 0x100 past WM_CLOSE.
    test edx, edx                 // The full message must match before checking WM_COMMAND.
    jz .Ldialog_enter
    dec edx
    jz .Lcommand
.Lignored_message:
    xor eax, eax
    ret
.Lclosing_dialog:
    // ExitProcess releases the window and timer after the loop sees the flag.
    mov byte ptr [rip + picoRunData + .Lclosing], 1
    jmp .Lhandled_leaf
.Lcommand:
#ifdef PICOCLICKER_WIDE_DIALOG
    cmp r8d, IDC_TOGGLE              // BN_CLICKED is zero.
    je .Ltoggle_message
    cmp r8w, 2                     // IDCANCEL from IsDialogMessageW (Esc).
    je .Lclosing_dialog
    jmp .Lignored_message
#else
    lea eax, [r8 - IDC_LEFT]
    cmp eax, IDC_TOGGLE - IDC_LEFT // BN_CLICKED is zero.
    je .Ltoggle_message
    ja .Lignored_message
    // Record the selection separately so an active click pair remains stable.
    mov byte ptr [rip + picoRunData + .Lselected_button], al
#endif
.Lhandled_leaf:
    lea eax, [rdx + 1]             // Close, destroy, and handled commands leave EDX zero.
    ret
.Lhotkey:
#if ID_HOTKEY == 1
    dec r8                        // The accepted ID is 1, and the callback no longer needs it.
#else
    cmp r8, ID_HOTKEY
#endif
    jne .Lignored_message
    cmp r9, 0x700000               // VK_F1 and no modifiers
    jne .Lignored_message
.Ltoggle_message:
    mov dl, 1

// Only handled messages enter the unwindable frame, with DL selecting the action.
.seh_proc .Ldialog_enter
.Ldialog_enter:
    push rbx
    .seh_pushreg rbx
    push rsi
    .seh_pushreg rsi
    push rdi
    .seh_pushreg rdi
    sub rsp, .Ldialog_stack
    .seh_stackalloc .Ldialog_stack
    .seh_endprologue

    // The outgoing argument area ends at 48; the edit buffer and cookie follow it.
    lea rbx, [rip + .Lmodern_iat_base]
    access_iat_cookie 0x8b, 0x43   // MOV RAX, [RBX+disp8]
    xor rax, rsp
    mov qword ptr [rsp + 48 + .Ledit_space], rax
    mov rsi, rcx
    lea rdi, [rip + picoRunData]

    test dl, dl                    // Dispatch only reaches this frame with DL equal to 0 or 1.
    jnz .Ltoggle

    xor eax, eax
    mov qword ptr [rsp + 32], rax
    lea edx, [rax + IDC_LEFT]
    lea r9d, [rax + 1]             // BST_CHECKED
    mov al, 0xf1                   // BM_SETCHECK
    mov r8d, eax
    call_import UI_API(SendDlgItemMessage)
    mov rcx, rsi
    xor edx, edx
    mov dl, ID_HOTKEY
    mov r8d, 0x4000                // MOD_NOREPEAT
    lea r9d, [rdx + 0x70 - ID_HOTKEY] // VK_F1
    call_import RegisterHotKey
    load_status_text busy
    xchg eax, ecx                  // JRCXZ can test the zero-extended BOOL directly.
    jrcxz .Lsave_idle
    load_status_text f1
.Lsave_idle:
    mov qword ptr [rdi + .Lidle_status], rdx
    jmp .Ltoggle_status

.Ltoggle:
    test byte ptr [rdi + .Lgeneration], 1
    jz .Lread_interval
    call .Lcancel_timer
    call .Lshow_start
    mov rdx, qword ptr [rdi + .Lidle_status]
.Ltoggle_status:
    call .Lstatus
.Lhandled_message:
    mov rcx, qword ptr [rsp + 48 + .Ledit_space]
    xor rcx, rsp
    call .Lcheck_cookie
    lea eax, [rcx + 1]             // The Win64 cookie check returns with RCX zero.
    add rsp, .Ldialog_stack
    pop rdi
    pop rsi
    pop rbx
    ret
.Lbad_interval:
    load_status_text interval
    jmp .Ltoggle_status
.Lread_interval:
    // Each start captures the interval and button; edits only affect the next start.
    lea r9, [rsp + 48]
    mov qword ptr [rsp + 32], r9
    mov rcx, rsi
    xor edx, edx
    mov dl, IDC_INTERVAL
    lea r8d, [rdx + 0x0d - IDC_INTERVAL]  // WM_GETTEXT
    lea r9d, [rdx + 7 - IDC_INTERVAL]     // Read a sixth character to detect truncation.
    call_import UI_API(SendDlgItemMessage)
    xchg eax, ecx                  // Move the length straight into the LOOP counter.
    jrcxz .Lbad_interval
    cmp ecx, 5
    ja .Lbad_interval
    lea r8, [rsp + 48]
    xor eax, eax
.Ldigit:
    movzx edx, EDIT_UNIT ptr [r8]
    sub edx, '0'
    cmp edx, 9
    ja .Lbad_interval
    imul eax, eax, 10
    add eax, edx
    NEXT_DIGIT(r8)
    loop .Ldigit                   // RCX is the validated character count.
    dec eax
    cmp eax, 59999
    ja .Lbad_interval
    inc eax
    mov dword ptr [rsp + 48], eax
    mov rcx, qword ptr [rdi + .Ltimer]
    test rcx, rcx
    jnz .Larm_timer
    xor edx, edx
    lea r8d, [rdx + 2]             // CREATE_WAITABLE_TIMER_HIGH_RESOLUTION
    mov r9d, 0x100002              // SYNCHRONIZE | TIMER_MODIFY_STATE
    call_import UI_API(CreateWaitableTimerEx)
    mov qword ptr [rdi + .Ltimer], rax
    xchg rax, rcx
    jrcxz .Ltimer_failed
.Larm_timer:
    mov r8d, dword ptr [rsp + 48]
#ifdef PICOCLICKER_WIDE_DIALOG
    imul eax, r8d, -10000          // Relative due time in units of 100 ns.
    cdqe
#else
    // The zero-extended period gives a signed due time with one instruction.
    imul rax, r8, -10000
#endif
    mov qword ptr [rsp + 48], rax
    lea rdx, [rsp + 48]
    xor r9d, r9d
    xorps xmm0, xmm0
    movaps xmmword ptr [rsp + 32], xmm0  // Both stack arguments are zero.
    call_import SetWaitableTimer
    xchg eax, ecx
    jrcxz .Ltimer_failed

#ifdef PICOCLICKER_WIDE_DIALOG
    mov edx, IDC_MIDDLE
    call .Lread_button
    cmp eax, 1                     // BST_CHECKED
    mov eax, 32                    // MOUSEEVENTF_MIDDLEDOWN
    je .Lsave_button
    mov edx, IDC_RIGHT
    call .Lread_button
    cmp eax, 1
    mov eax, 2                     // Left is the default if neither radio is checked.
    jne .Lsave_button
    mov al, 8                      // MOUSEEVENTF_RIGHTDOWN
.Lsave_button:
#else
    movzx eax, byte ptr [rdi + .Lselected_button]
    load_button_flags
#endif
    mov dword ptr [rdi + .Lclick_pair + .Lmouse_flags], eax
    add eax, eax                   // Each release flag follows its press flag.
    mov dword ptr [rdi + .Lclick_pair + .Linput_size + .Lmouse_flags], eax
    inc dword ptr [rdi + .Lgeneration]
    call .Lshow_stop
    load_status_text on
    jmp .Lreport_start
.Ltimer_failed:
    load_status_text timer_error
.Lreport_start:
    jmp .Ltoggle_status
.seh_endproc

// Advance the generation before cancelling so a pending signal is discarded.
.Lcancel_timer:
    test byte ptr [rdi + .Lgeneration], 1
    jz .Lcancel_return
    inc dword ptr [rdi + .Lgeneration]
    mov rcx, qword ptr [rdi + .Ltimer]
    tail_import CancelWaitableTimer
.Lcancel_return:
    ret

// Callers know which transition occurred. The leaf helpers share their Win64
// argument area and let the API return directly to the caller.
#ifdef PICOCLICKER_WIDE_DIALOG
.Lread_button:
    // Read the actual radio state so keyboard and programmatic selection work too.
    xor r9d, r9d
    mov qword ptr [rsp + 40], r9
    mov r8d, 0xf0                  // BM_GETCHECK
    mov rcx, rsi
    tail_import SendDlgItemMessageW

.Lshow_start:
    xor edx, edx
    jmp .Ltoggle_label
.Lshow_stop:
    mov edx, 1
.seh_proc .Ltoggle_label
.Ltoggle_label:
    push rdi
    .seh_pushreg rdi
    push rbp
    .seh_pushreg rbp
    sub rsp, 40
    .seh_stackalloc 40
    .seh_endprologue
    mov edi, edx
    mov ebp, IDC_INTERVAL
.Llock_control:
    // The interval and radio IDs are contiguous. Leave Stop available.
    mov rcx, rsi
    mov edx, ebp
    call_import GetDlgItem
    mov rcx, rax
    mov edx, edi
    xor edx, 1                     // Enable only while stopped.
    call_import EnableWindow
    inc ebp
    cmp ebp, IDC_RIGHT + 1
    jne .Llock_control
    load_status_text start
    test edi, edi
    jz .Lset_toggle
    load_status_text stop
.Lset_toggle:
    mov al, IDC_TOGGLE
    call .Lset_text
    add rsp, 40
    pop rbp
    pop rdi
    ret
.seh_endproc
#else
.Lshow_start:
    lea rdx, [rip + .Lstart]
    jmp .Ltoggle_label
.Lshow_stop:
    lea rdx, [rip + .Lstop_label]
.Ltoggle_label:
    mov al, IDC_TOGGLE
    jmp .Lset_text

#endif
// These leaf helpers reuse the caller's shadow space and fifth argument slot.
.Lstatus:
    mov al, IDC_STATUS
.Lset_text:
    mov qword ptr [rsp + 40], rdx
    movzx edx, al
    xor r9d, r9d
    lea r8d, [r9 + 0x0c]          // WM_SETTEXT
    mov rcx, rsi
    tail_import UI_API(SendDlgItemMessage)

.att_syntax prefix
