; 64 KiB z86_pc platform ROM image exercising a 32-bit paged Ring-0 / Ring-3 preemptive microkernel:
;   - Reset vector (F000:FFF0) configures VGA text planes, copies the 16 KiB kernel from F000:0000
;     into physical RAM at 0x0000_8000, and jumps to 0x0000:0x8000.
;   - Transitions to 32-bit Protected Mode + IA-32 Paging (CR0.PE|WP|PG, CR4.PSE|PGE) with:
;       * 4 MiB PSE + Global (G=1) supervisor kernel mapping at 0x0000_0000..0x003F_FFFF
;       * Two isolated Ring-3 user address spaces (Task A: CR3=0x100000, Task B: CR3=0x101000)
;       * Demand-paged user BSS (#PF P=0 -> frame allocation + PTE install + INVLPG + IRETD)
;       * Copy-on-Write shared user data (#PF err=0x07 under CR0.WP=1 -> 4 KiB copy + INVLPG + IRETD)
;       * Ring-3 DPL=3 INT 0x80 system calls via 32-bit TSS Ring-0 stack switch
;       * Preemptive hardware 8254 PIT IRQ0 (8259A PIC vector 0x20) scheduler switching CR3 + TSS.ESP0

bits 16
org 0x8000

kernel16:
    cli
    ; Enable Fast A20
    in al, 0x92
    or al, 0x02
    out 0x92, al

    o32 lgdt [gdt_desc]
    o32 lidt [idt_desc]

    mov eax, cr0
    or eax, 0x00000001          ; CR0.PE = 1
    mov cr0, eax
    jmp dword 0x08:kernel32

bits 32
kernel32:
    mov ax, 0x10
    mov ds, ax
    mov es, ax
    mov fs, ax
    mov gs, ax
    mov ss, ax
    mov esp, 0x00088000

    ; Clear 0x0010_0000 .. 0x0010_7FFF (page directories/tables) and 0x0020_0000 .. 0x0020_9FFF (user frames)
    cld
    xor eax, eax
    mov edi, 0x00100000
    mov ecx, (0x8000 / 4)
    rep stosd

    mov edi, 0x00200000
    mov ecx, (0xa000 / 4)
    rep stosd

    ; Copy Ring-3 user code template into physical frame 0x0020_0000 (mapped at linear 0x0040_0000)
    mov esi, user_code_begin
    mov edi, 0x00200000
    mov ecx, (user_code_end - user_code_begin)
    rep movsb

    ; Initialize shared read-only CoW physical frame at 0x0020_5000
    mov dword [0x00205000], 0xcafe1234
    mov dword [0x00205ffc], 0x55aacc33

    ; Build PD_A (0x0010_0000) and PD_B (0x0010_1000):
    ;   PDE[0] = 0x0000_0183 (4 MiB PSE, Global G=1, Supervisor U/S=0, R/W=1, P=1)
    ;   PDE[1] = PT_A (0x0010_2007) / PT_B (0x0010_3007) (4 KiB PT, U/S=1, R/W=1, P=1)
    mov dword [0x00100000], 0x00000183
    mov dword [0x00100004], 0x00102007
    mov dword [0x00101000], 0x00000183
    mov dword [0x00101004], 0x00103007

    ; Populate PT_A (0x0010_2000) for linear 0x0040_0000..0x0040_3FFF:
    ;   PTE[0] (0x0040_0000): user code  -> 0x0020_0005 (U/S=1, R/W=0, P=1)
    ;   PTE[1] (0x0040_1000): user stack -> 0x0020_1007 (U/S=1, R/W=1, P=1)
    ;   PTE[2] (0x0040_2000): demand BSS -> 0x0000_0000 (P=0!)
    ;   PTE[3] (0x0040_3000): shared CoW -> 0x0020_5005 (U/S=1, R/W=0, P=1)
    mov dword [0x00102000], 0x00200005
    mov dword [0x00102004], 0x00201007
    mov dword [0x00102008], 0x00000000
    mov dword [0x0010200c], 0x00205005

    ; Populate PT_B (0x0010_3000) for linear 0x0040_0000..0x0040_3FFF:
    mov dword [0x00103000], 0x00200005
    mov dword [0x00103004], 0x00202007
    mov dword [0x00103008], 0x00000000
    mov dword [0x0010300c], 0x00205005

    ; Populate IDT gates:
    ;   0x0E (#PF):  DPL=0 32-bit interrupt gate (0x8E) -> isr_pf
    ;   0x20 (IRQ0): DPL=0 32-bit interrupt gate (0x8E) -> isr_irq0
    ;   0x80 (SVC):  DPL=3 32-bit interrupt gate (0xEE) -> isr_syscall
    mov eax, isr_pf
    mov edi, idt_table + 0x0e * 8
    mov bl, 0x8e
    call set_idt_gate

    mov eax, isr_irq0
    mov edi, idt_table + 0x20 * 8
    mov bl, 0x8e
    call set_idt_gate

    mov eax, isr_syscall
    mov edi, idt_table + 0x80 * 8
    mov bl, 0xee
    call set_idt_gate

    ; Initialize 32-bit TSS (selector 0x28): ESP0 = Task A kernel stack top (0x0009_0000), SS0 = 0x10
    mov dword [tss32 + 4], 0x00090000
    mov word  [tss32 + 8], 0x0010
    mov word  [tss32 + 102], 104
    mov ax, 0x28
    ltr ax

    ; Prepare Task B's initial saved kernel-stack frame at 0x0009_4000 - 68 so IRQ0 switches directly to Task B!
    mov edi, 0x00094000 - 68
    mov dword [edi + 0],  0x00000001    ; EDI = task_id (1 = Task B)
    mov dword [edi + 4],  0x33334444    ; ESI = demand-page test value for Task B
    mov dword [edi + 8],  0xbbbb9abc    ; EBP = CoW write value for Task B
    mov dword [edi + 12], 0
    mov dword [edi + 16], 0
    mov dword [edi + 20], 0
    mov dword [edi + 24], 0
    mov dword [edi + 28], 0
    mov dword [edi + 32], 0x23          ; DS
    mov dword [edi + 36], 0x23          ; ES
    mov dword [edi + 40], 0x23          ; FS
    mov dword [edi + 44], 0x23          ; GS
    mov dword [edi + 48], 0x00400000    ; User EIP
    mov dword [edi + 52], 0x1b          ; User CS (Ring 3)
    mov dword [edi + 56], 0x00000202    ; EFLAGS (IF = 1!)
    mov dword [edi + 60], 0x00401ff0    ; User ESP
    mov dword [edi + 64], 0x23          ; User SS (Ring 3)
    mov [task_esp + 4], edi

    ; Enable CR4.PSE (bit 4) | CR4.PGE (bit 7), load CR3 = PD_A (0x0010_0000), enable CR0.PG | CR0.WP | CR0.PE
    mov eax, 0x00000090
    mov cr4, eax
    mov eax, 0x00100000
    mov cr3, eax
    mov eax, cr0
    or eax, 0x80010001          ; PG=1, WP=1, PE=1
    mov cr0, eax
    jmp short paging_on
paging_on:

    ; Remap 8259A PIC: Master -> 0x20..0x27, Slave -> 0x28..0x2F, unmask only IRQ0 (PIT)
    mov al, 0x11
    out 0x20, al
    out 0xa0, al
    mov al, 0x20
    out 0x21, al
    mov al, 0x28
    out 0xa1, al
    mov al, 0x04
    out 0x21, al
    mov al, 0x02
    out 0xa1, al
    mov al, 0x01
    out 0x21, al
    out 0xa1, al
    mov al, 0xfe                ; Enable IRQ0 only
    out 0x21, al
    mov al, 0xff
    out 0xa1, al

    ; Program PIT channel 0 mode 2, divisor = 200 (~16,700 CPU clocks per tick)
    mov al, 0x34
    out 0x43, al
    mov ax, 200
    out 0x40, al
    mov al, ah
    out 0x40, al

    ; Enter Task A (task_id = 0) in Ring 3 via IRETD!
    mov dword [current_task], 0
    mov ax, 0x23
    mov ds, ax
    mov es, ax
    mov fs, ax
    mov gs, ax

    mov edi, 0x00000000         ; EDI = task_id (0 = Task A)
    mov esi, 0x11112222         ; ESI = demand-page value for Task A
    mov ebp, 0xaaaa5678         ; EBP = CoW write value for Task A
    xor eax, eax
    xor ebx, ebx
    xor ecx, ecx
    xor edx, edx

    push dword 0x23             ; SS (Ring 3)
    push dword 0x00401ff0       ; ESP
    push dword 0x00000202       ; EFLAGS (IF=1)
    push dword 0x1b             ; CS (Ring 3)
    push dword 0x00400000       ; EIP
    iretd

set_idt_gate:
    mov [edi + 0], ax
    mov word [edi + 2], 0x0008
    mov byte [edi + 4], 0x00
    mov [edi + 5], bl
    shr eax, 16
    mov [edi + 6], ax
    ret

isr_pf:
    push ds
    push es
    push fs
    push gs
    pushad

    mov ax, 0x10
    mov ds, ax
    mov es, ax

    mov eax, [esp + 48]         ; #PF error code
    mov ebx, cr2                ; Faulting linear address
    mov ecx, [current_task]     ; 0 = Task A, 1 = Task B
    mov edx, ecx
    shl edx, 12
    add edx, 0x00102000         ; EDX = PT base for current task

    mov esi, ebx
    and esi, 0xfffff000
    cmp esi, 0x00402000
    jne .check_cow
    test eax, 0x01
    jnz kernel_panic

    mov edi, ecx
    shl edi, 12
    add edi, 0x00203007         ; U/S=1, R/W=1, P=1
    mov [edx + 2 * 4], edi
    invlpg [0x00402000]
    inc dword [pf_demand_count]
    jmp .pf_done

.check_cow:
    cmp esi, 0x00403000
    jne kernel_panic
    and eax, 0x07
    cmp eax, 0x07
    jne kernel_panic

    mov edi, ecx
    shl edi, 12
    add edi, 0x00206000
    mov esi, 0x00205000
    push edi
    mov ecx, 1024
    cld
    rep movsd
    pop edi
    or edi, 0x007               ; U/S=1, R/W=1, P=1
    mov [edx + 3 * 4], edi
    invlpg [0x00403000]
    inc dword [pf_cow_count]

.pf_done:
    popad
    pop gs
    pop fs
    pop es
    pop ds
    add esp, 4
    iretd

isr_irq0:
    push ds
    push es
    push fs
    push gs
    pushad

    mov ax, 0x10
    mov ds, ax
    mov es, ax

    mov eax, [current_task]
    mov [task_esp + eax * 4], esp

    xor eax, 1
    mov [current_task], eax

    mov ebx, eax
    shl ebx, 14
    add ebx, 0x00090000
    mov [tss32 + 4], ebx

    mov ecx, eax
    shl ecx, 12
    add ecx, 0x00100000
    mov cr3, ecx

    mov esp, [task_esp + eax * 4]
    inc dword [irq_switches]

    mov al, 0x20
    out 0x20, al

    popad
    pop gs
    pop fs
    pop es
    pop ds
    iretd

isr_syscall:
    push ds
    push es
    push fs
    push gs
    pushad

    mov ax, 0x10
    mov ds, ax
    mov es, ax

    mov eax, [esp + 28]         ; User EAX
    mov edi, [esp + 0]          ; User EDI (task_id)
    cmp edi, 1
    ja kernel_panic

    cmp eax, 1
    jne .check_done_call
    inc dword [syscall_count + edi * 4]
    mov ebx, [esp + 16]         ; User EBX
    xor ebx, 0x5a5a5a5a
    mov [esp + 28], ebx         ; Return in User EAX
    jmp .svc_ret

.check_done_call:
    cmp eax, 2
    jne kernel_panic
    mov dword [task_done + edi * 4], 1

    cmp dword [task_done + 0], 1
    jne .not_yet
    cmp dword [task_done + 4], 1
    jne .not_yet
    cmp dword [irq_switches], 4
    jb .not_yet

    cmp dword [pf_demand_count], 2
    jne kernel_panic
    cmp dword [pf_cow_count], 2
    jne kernel_panic
    cmp dword [syscall_count + 0], 1
    jb kernel_panic
    cmp dword [syscall_count + 4], 1
    jb kernel_panic

    cmp dword [0x00203000], 0x11112222
    jne kernel_panic
    cmp dword [0x00204000], 0x33334444
    jne kernel_panic
    cmp dword [0x00205000], 0xcafe1234
    jne kernel_panic
    cmp dword [0x00206000], 0xaaaa5678
    jne kernel_panic
    cmp dword [0x00206ffc], 0x55aacc33
    jne kernel_panic
    cmp dword [0x00207000], 0xbbbb9abc
    jne kernel_panic
    cmp dword [0x00207ffc], 0x55aacc33
    jne kernel_panic

    cli
    mov al, 0xff
    out 0x21, al

    ; Planar VGA 0xA0000 ordering regression (PCD=0 PTE, ENABLE_DEVICE_MMIO=0):
    ; 1) Verify LOW_1MB_UC_MASK suppresses SB->LB store forwarding on 0xA0000
    ;    (writes masked off by GC Bit Mask=0x00 must read back the latched plane byte).
    ; 2) Verify multi-byte planar VGA write completes before an immediate OUT 0x3CF
    ;    alters the GC Bit Mask (main_memory vga_busy -> iobus_adapter holdoff).
    mov dx, 0x03c2
    mov al, 0x03                ; enable VGA RAM + color CRTC
    out dx, al
    mov dx, 0x03c4
    mov ax, 0x0604              ; SEQ[4]: odd/even disabled, chain4=0 (planar)
    out dx, ax
    mov ax, 0x0102              ; SEQ[2]: Map Mask = plane 0
    out dx, ax
    mov dx, 0x03ce
    mov ax, 0x0506              ; GC[6]: 64 KiB @ 0xA0000, graphics mode
    out dx, ax
    mov ax, 0x0005              ; GC[5]: write mode 0, read mode 0
    out dx, ax
    mov ax, 0x0004              ; GC[4]: read plane 0
    out dx, ax
    mov ax, 0x0003              ; GC[3]: replace, rotate 0
    out dx, ax
    mov ax, 0x0001              ; GC[1]: disable set/reset
    out dx, ax
    mov ax, 0xff08              ; GC[8]: Bit Mask = 0xFF
    out dx, ax

    mov byte [0x000a0000], 0xa5 ; warm DTLB + store 0xA5 in plane 0
    mov al, [0x000a0000]        ; load latch = 0xA5
    cmp al, 0xa5
    jne kernel_panic

    mov dx, 0x03ce
    mov ax, 0x0008              ; GC[8]: Bit Mask = 0x00 (writes preserve latch)
    out dx, ax
    mov byte [0x000a0000], 0x5a ; masked off by VGA Bit Mask=0x00
    mov al, [0x000a0000]        ; must NOT store-forward 0x5A; must read 0xA5
    cmp al, 0xa5
    jne kernel_panic

    mov dx, 0x03ce
    mov ax, 0xff08              ; GC[8]: Bit Mask = 0xFF (index stays 8)
    out dx, ax
    mov word [0x000a0010], 0x0000
    mov ax, [0x000a0010]        ; load latch = 0x00
    mov dx, 0x03cf
    xor al, al                  ; new Bit Mask = 0x00
    mov word [0x000a0010], 0x3c69 ; 2-byte planar write: byte0=0x69, byte1=0x3C
    out dx, al                  ; must NOT preempt byte1 write in main_memory!
    mov ax, [0x000a0010]
    cmp ax, 0x3c69
    jne kernel_panic

    ; Restore text-mode 0xB8000 aperture before writing console marker.
    mov dx, 0x03ce
    mov ax, 0xff08
    out dx, ax
    mov ax, 0x0e06              ; GC[6]: 32 KiB @ 0xB8000, odd/even text
    out dx, ax
    mov dx, 0x03c4
    mov ax, 0x0204
    out dx, ax
    mov ax, 0x0302
    out dx, ax

    mov esi, pass_msg
    mov edi, 0x000b8000
.write_vga:
    lodsb
    test al, al
    jz .halt_ok
    mov ah, 0x0a
    stosw
    jmp .write_vga

.halt_ok:
    mov al, 0xa9
    out 0x80, al
    hlt
    jmp .halt_ok

.not_yet:
    mov dword [esp + 28], 0
.svc_ret:
    popad
    pop gs
    pop fs
    pop es
    pop ds
    iretd

kernel_panic:
    cli
    mov esi, fail_msg
    mov edi, 0x000b8000
.fail_vga:
    lodsb
    test al, al
    jz .halt_fail
    mov ah, 0x4f
    stosw
    jmp .fail_vga
.halt_fail:
    mov al, 0xee
    out 0x80, al
    hlt
    jmp .halt_fail

user_code_begin:
    mov [0x00402000], esi
    cmp [0x00402000], esi
    jne user_bad

    cmp dword [0x00403000], 0xcafe1234
    jne user_bad
    mov [0x00403000], ebp
    cmp [0x00403000], ebp
    jne user_bad
    cmp dword [0x00403ffc], 0x55aacc33
    jne user_bad

    mov ebx, ebp
    mov eax, 1
    int 0x80
    mov edx, ebp
    xor edx, 0x5a5a5a5a
    cmp eax, edx
    jne user_bad

user_wait_preempt:
    mov ecx, 2048
.spin:
    cmp [0x00402000], esi
    jne user_bad
    cmp [0x00403000], ebp
    jne user_bad
    dec ecx
    jnz .spin

    mov eax, 2
    int 0x80
    jmp user_wait_preempt

user_bad:
    mov eax, 0xdead
    int 0x80
    jmp user_bad
user_code_end:

align 16
gdt_table:
    dq 0x0000000000000000       ; 0x00: Null
    dq 0x00cf9b000000ffff       ; 0x08: Ring-0 32-bit flat code
    dq 0x00cf93000000ffff       ; 0x10: Ring-0 32-bit flat data
    dq 0x00cffb000000ffff       ; 0x18 (0x1B): Ring-3 32-bit flat code (DPL=3)
    dq 0x00cff3000000ffff       ; 0x20 (0x23): Ring-3 32-bit flat data (DPL=3)
    dw 0x0067
    dw tss32
    db 0x00
    db 0x89
    db 0x00
    db 0x00
gdt_end:

gdt_desc:
    dw gdt_end - gdt_table - 1
    dd gdt_table

idt_desc:
    dw 256 * 8 - 1
    dd idt_table

align 16
current_task:    dd 0
task_esp:        dd 0, 0
pf_demand_count: dd 0
pf_cow_count:    dd 0
irq_switches:    dd 0
syscall_count:   dd 0, 0
task_done:       dd 0, 0

pass_msg: db "Z86_PAGED_OS_PASS", 0
fail_msg: db "Z86_PAGED_OS_FAIL", 0

align 16
tss32:
    times 104 db 0

align 16
idt_table:
    times 256 dq 0

kernel_end:

; ============================================================================
; Reset bootstrap at ROM offset 0xFC00 (CS=F000, IP=FC00) and reset vector at 0xFFF0
; ============================================================================
bits 16
times 0xfc00 - ($ - $$) db 0
boot_copy:
    cli
    xor ax, ax
    mov es, ax
    mov ss, ax
    mov sp, 0x7c00

    ; Configure legacy VGA text aperture (0xB8000 odd/even planes 0/1)
    mov dx, 0x3c4
    mov ax, 0x0302
    out dx, ax
    mov ax, 0x0204
    out dx, ax
    mov dx, 0x3ce
    mov ax, 0x1005
    out dx, ax
    mov ax, 0x0e06
    out dx, ax
    mov ax, 0xff08
    out dx, ax

    ; Copy 16 KiB kernel image from CS:0x0000 (ROM offset 0) to physical 0x0000:0x8000
    cld
    xor si, si
    mov di, 0x8000
    mov cx, 0x2000
    cs rep movsw

    xor ax, ax
    mov ds, ax
    jmp 0x0000:0x8000

times 0xfff0 - ($ - $$) db 0
reset_vec:
    cli
    jmp near boot_copy
times 0x10000 - ($ - $$) db 0
