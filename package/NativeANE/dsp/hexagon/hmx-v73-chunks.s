// v73 HMX FP16 reduction over multiple 64 KiB spans. LLVM's upstream
// assembler lacks HMX mnemonics. These packet words are taken verbatim
// from the Qualcomm assembly of this project's hmx-v73.s (same registers).
// r0=A, r1=B, r2=C, r3=current byte span minus one, r4=scale,
// r5=remaining byte count. End the reduction with exactly one FP16 store.
.text
.globl hmx_dot_chunks
.hidden hmx_dot_chunks
.type hmx_dot_chunks,@function
.p2align 4
hmx_dot_chunks:
  .word 0x9204c3fe   // bias = mxmem2(r4)
  .word 0xa6e0c013   // mxclracc.hf
.Lpanel:
  .word 0x920043e2   // { activation.hf = mxmem(r0,r3):deep
  .word 0x9201e3ef   //   weight.hf = mxmem(r1,r3) }
  r6 = add(r3,#1)
  r5 = sub(r5,r6)
  p0 = cmp.eq(r5,#0)
  if (p0) jump .Ldone
  r0 = add(r0,r6)
  r1 = add(r1,r6)
  r6 = add(r5,#-1)
  r3 = minu(r3,r6)
  jump .Lpanel
.Ldone:
  r5 = #0
  .word 0xa6e2e504   // mxmem(r2,r5):after.hf = acc
  jumpr r31
.size hmx_dot_chunks, .-hmx_dot_chunks
