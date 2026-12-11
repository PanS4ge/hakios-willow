.global _Head
_Head:
  adr   x1, _End
  b     _Start

  .quad 0x80000         /* Text Offset */
  .quad 0x2000000       /* Image Size (32MB) */
  .quad 0xA             /* Flags */
  .quad 0
  .quad 0
  .quad 0
  .ascii "ARMd"
  .word 0

_Start:
  mov   x4, x1
  ldr   x5, =0x5FC00000
  cmp   x4, x5
  b.eq  _Entry
  ldr   x6, =0x300000

_CopyLoop:
  ldp   x2, x3, [x4], #16
  stp   x2, x3, [x5], #16
  subs  x6, x6, #16
  b.ne  _CopyLoop

  /* Copy XNUP payload */
  ldr   w2, [x4]
  movz  w3, #0x4E58
  movk  w3, #0x5055, lsl #16
  cmp   w2, w3
  b.ne  _NoPayload
  ldr   w6, [x4, #4]    /* Payload Size */
  add   x6, x6, #23     /* Header + Round Up to 16 */
  and   x6, x6, #~15
  movz  x5, #(0xF0000000 >> 16), lsl #16

_PayloadLoop:
  ldp   x2, x3, [x4], #16
  stp   x2, x3, [x5], #16
  subs  x6, x6, #16
  b.ne  _PayloadLoop

_NoPayload:
  ldr   x5, =0x5FC00000

_Entry:
  br    x5

.balign 16
_End:
