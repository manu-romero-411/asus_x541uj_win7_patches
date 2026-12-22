// pio_x64.s -- port I/O primitives for the x64 build.
//
// clang does not inline __inl/__outl for the Windows x64 target: it emits calls
// to compiler-rt helpers (__inl, __outl) that a freestanding driver does not
// link against, so the two instructions are spelled out here.
//
// Win64 calling convention: ULONG f(USHORT port) -> port in CX, result in EAX;
// VOID f(USHORT port, ULONG value) -> port in CX, value in EDX.

	.text

	.globl	ElanPortInLong
ElanPortInLong:
	movl	%ecx, %edx
	inl	%dx, %eax
	ret

	.globl	ElanPortOutLong
ElanPortOutLong:
	movl	%ecx, %r8d
	movl	%edx, %eax
	movl	%r8d, %edx
	outl	%eax, %dx
	ret
