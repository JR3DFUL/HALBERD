SECTIONS {
  . = 0x81000000;
  .text : { *(.text*) }
  /DISCARD/ : { *(.MIPS.*) *(.reginfo) *(.pdr) *(.comment) *(.gnu.attributes) *(.mdebug*) }
}
