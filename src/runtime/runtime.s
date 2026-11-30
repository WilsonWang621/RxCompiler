# Generated from src/runtime/runtime.c with Clang 22 for RV32IM / ILP32.
	.attribute	4, 16
	.attribute	5, "rv32i2p1_m2p0_zmmul1p0"
	.file	"runtime.c"
	.text
	.globl	get_i32
	.p2align	2
	.type	get_i32,@function
get_i32:
	addi	sp, sp, -16
	sw	ra, 12(sp)
	sw	zero, 8(sp)
	lui	a0, %hi(.L.str)
	addi	a0, a0, %lo(.L.str)
	addi	a1, sp, 8
	call	scanf
	lw	a0, 8(sp)
	lw	ra, 12(sp)
	addi	sp, sp, 16
	jalr	zero, 0(ra)
.Lfunc_end0:
	.size	get_i32, .Lfunc_end0-get_i32
	.globl	print_i32
	.p2align	2
	.type	print_i32,@function
print_i32:
	lui	a1, %hi(.L.str)
	addi	a1, a1, %lo(.L.str)
	addi	a2, a0, 0
	addi	a0, a1, 0
	addi	a1, a2, 0
	tail	printf
.Lfunc_end1:
	.size	print_i32, .Lfunc_end1-print_i32
	.globl	println_i32
	.p2align	2
	.type	println_i32,@function
println_i32:
	lui	a1, %hi(.L.str.1)
	addi	a1, a1, %lo(.L.str.1)
	addi	a2, a0, 0
	addi	a0, a1, 0
	addi	a1, a2, 0
	tail	printf
.Lfunc_end2:
	.size	println_i32, .Lfunc_end2-println_i32
	.globl	__rx_alloc
	.p2align	2
	.type	__rx_alloc,@function
__rx_alloc:
	tail	malloc
.Lfunc_end3:
	.size	__rx_alloc, .Lfunc_end3-__rx_alloc
	.type	.L.str,@object
	.section	.rodata.str1.1,"aMS",@progbits,1
.L.str:
	.asciz	"%d"
	.size	.L.str, 3

	.type	.L.str.1,@object
.L.str.1:
	.asciz	"%d\n"
	.size	.L.str.1, 4

	.section	".note.GNU-stack","",@progbits
	.addrsig
