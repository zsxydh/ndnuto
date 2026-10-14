/* GRND 用户程序链接脚本: 加载到虚拟地址 0x400000 (多页代码区)
 *
 * 入口约定: 内核固定跳转 0x400000 —— 用户程序的 _start 必须是
 * 二进制的第一段代码。给 _start 加:
 *     __attribute__((section(".text.entry")))
 * 即可放进下面最优先的 .text.entry 段 (如 apps/qithon.c)。
 * 没有该段的程序 (如 prog_a/prog_b, -O1 内联后 .text 首函数即入口)
 * 不受影响, .text 仍在 0x400000 开始。 */
ENTRY(_start)
SECTIONS
{
  . = 0x400000;
  .text.entry : { *(.text.entry) }   /* 入口段最优先: 保证 0x400000 处是 _start */
  .text   : { *(.text .text.*) }
  .rodata : { *(.rodata .rodata.*) }
  .data   : { *(.data .data.*) }
  .bss    : { *(.bss .bss.*) *(COMMON) }
  /DISCARD/ : { *(.comment) *(.eh_frame) *(.eh_frame_hdr) *(.note*) }
}
