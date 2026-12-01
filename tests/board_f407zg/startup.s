  .syntax unified
  .cpu cortex-m4
  .fpu fpv4-sp-d16
  .thumb

  .global g_pfnVectors
  .global Reset_Handler
  .global Default_Handler

  .section .isr_vector,"a",%progbits
  .type g_pfnVectors, %object
g_pfnVectors:
  .word _estack
  .word Reset_Handler
  .rept 97
  .word Default_Handler
  .endr

  .section .text.Reset_Handler,"ax",%progbits
  .weak Reset_Handler
  .type Reset_Handler, %function
Reset_Handler:
  ldr r0, =_estack
  mov sp, r0

  ldr r0, =SystemInit
  blx r0

  /* copy .data from FLASH */
  ldr r0, =_sidata
  ldr r1, =_sdata
  ldr r2, =_edata
copy_data:
  cmp r1, r2
  bhs copy_done
  ldr r3, [r0], #4
  str r3, [r1], #4
  b copy_data
copy_done:

  /* zero .bss */
  ldr r1, =_sbss
  ldr r2, =_ebss
  movs r3, #0
zero_bss:
  cmp r1, r2
  bhs zero_done
  str r3, [r1], #4
  b zero_bss
zero_done:

  bl main
  b .
  .size Reset_Handler, .-Reset_Handler

  .section .text.Default_Handler,"ax",%progbits
  .thumb_func
Default_Handler:
  b .
  .size Default_Handler, .-Default_Handler
