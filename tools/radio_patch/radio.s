.syntax unified
.arm

.equ GetAppName,       0x38204
.equ IsAvailable,      0x38290
.equ Activate,         0x3ae24
.equ SetLastModeStack, 0x3c0a4
.equ Strcmp,            0x7418
.equ NoAudioName,      0x68618

// These sections are inserted at their original virtual addresses.
// Encode branches without relocations so the code remains position independent.
.macro jump opcode, target
    .word \opcode | (((\target - (base + (. - section_start) + 8)) >> 2) & 0xffffff)
.endm

.macro region name, address
    .section .patch_\name,"ax",%progbits
    .set base, \address
    .set section_start, .
.endm

.equ B,   0xea000000
.equ BL,  0xeb000000
.equ BEQ, 0x0a000000

// The stock branch after this diagnostic is 0x168f4 (apply volume state).
region 16898, 0x16898
jump B, 0x168f4
.equ IsRadioName, 0x1689c
is_radio_name:
    cmp r0, #0
    bxeq lr
    push {r4, r5, r6, lr}
    mov r4, r0
    adr r5, radio_names
    mov r6, #5
compare_name:
    ldr r1, [r5], #4
    add r1, r1, r5
    mov r0, r4
    jump BL, Strcmp
    cmp r0, #0
    moveq r0, #1
    popeq {r4, r5, r6, pc}
    subs r6, r6, #1
    bne compare_name
    mov r0, #0
    pop {r4, r5, r6, pc}
radio_names:
    .word 0x61aec - (base + (. - section_start) + 4) // amradio
    .word 0x61af4 - (base + (. - section_start) + 4) // fmradio
    .word 0x61afc - (base + (. - section_start) + 4) // dab
    .word 0x61b00 - (base + (. - section_start) + 4) // satradio
    .word 0x61b0c - (base + (. - section_start) + 4) // xmaudio

// Replace a diagnostic in activatePrevious. Its continuation stays stock.
region 3b498, 0x3b498
jump B, 0x3b4e8
.equ IsAvailableFallback, 0x3b49c
    cmp r0, #0
    jump BEQ, IsAvailable
    push {r0, lr}
    jump BL, GetAppName
    jump BL, IsRadioName
    cmp r0, #0
    pop {r0, lr}
    movne r0, #0
    bxne lr
    jump B, IsAvailable

.equ ActivateFallback, 0x3b4c4
    push {r0, r1, r2, lr}
    jump BL, GetAppName
    jump BL, IsRadioName
    cmp r0, #0
    pop {r0, r1, r2, lr}
    movne r0, #0
    bxne lr
    jump B, Activate

// Reconnect expiry normally proceeds to activatePrevious after this diagnostic.
region 3bd94, 0x3bd94
jump B, 0x3bde4
.equ RestoreLastMode, 0x3bd98
    push {r0, r1, r2, lr}
    jump BL, IsRadioName
    cmp r0, #0
    ldrne r0, no_audio_name
load_no_audio_name:
    addne r0, pc, r0
    strne r0, [sp]
    pop {r0, r1, r2, lr}
    jump B, SetLastModeStack
no_audio_name:
    .word NoAudioName - (base + (load_no_audio_name - section_start) + 8)

region 16828, 0x16828
jump BL, RestoreLastMode

// Filter previous, last broadcast, and default candidates in
// getFirstAvailableSource. Its already-active candidate remains eligible.
region 3a398, 0x3a398
jump BL, IsAvailableFallback
region 3a3bc, 0x3a3bc
jump BL, IsAvailableFallback
region 3a3d8, 0x3a3d8
jump BL, IsAvailableFallback

// Shared fallback used by reconnect expiry and source disconnect notifications.
region 3b3dc, 0x3b3dc
jump BL, IsAvailableFallback
region 3b3f8, 0x3b3f8
jump BL, IsAvailableFallback

// A last-broadcast UIA status event can request activation directly.
region 3dd18, 0x3dd18
jump BL, ActivateFallback
