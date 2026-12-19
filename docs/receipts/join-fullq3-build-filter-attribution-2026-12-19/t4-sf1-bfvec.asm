
/tmp/jitcode-sorted_merge_parallel4_buildmaskfast_vec_matchmask_blk8bin_semivec_bfvec_c32_hoist.bin:     file format binary


Disassembly of section .data:

0000000000000000 <.data>:
   0:	55                   	push   rbp
   1:	41 57                	push   r15
   3:	41 56                	push   r14
   5:	41 55                	push   r13
   7:	41 54                	push   r12
   9:	53                   	push   rbx
   a:	48 81 ec d8 00 00 00 	sub    rsp,0xd8
  11:	45 31 f6             	xor    r14d,r14d
  14:	48 83 bf 10 01 00 00 	cmp    QWORD PTR [rdi+0x110],0x0
  1b:	00 
  1c:	0f 84 9f 00 00 00    	je     0xc1
  22:	48 83 bf 18 01 00 00 	cmp    QWORD PTR [rdi+0x118],0x0
  29:	00 
  2a:	0f 84 91 00 00 00    	je     0xc1
  30:	48 8b 07             	mov    rax,QWORD PTR [rdi]
  33:	48 8b 8f 50 01 00 00 	mov    rcx,QWORD PTR [rdi+0x150]
  3a:	48 89 ca             	mov    rdx,rcx
  3d:	48 0f af d0          	imul   rdx,rax
  41:	48 89 d6             	mov    rsi,rdx
  44:	48 c1 ee 02          	shr    rsi,0x2
  48:	48 83 c1 01          	add    rcx,0x1
  4c:	48 0f af c8          	imul   rcx,rax
  50:	48 89 c8             	mov    rax,rcx
  53:	48 c1 e8 02          	shr    rax,0x2
  57:	48 39 c6             	cmp    rsi,rax
  5a:	73 62                	jae    0xbe
  5c:	49 89 f0             	mov    r8,rsi
  5f:	4c 8b 4f 10          	mov    r9,QWORD PTR [rdi+0x10]
  63:	4c 8b 57 18          	mov    r10,QWORD PTR [rdi+0x18]
  67:	48 8b 5f 08          	mov    rbx,QWORD PTR [rdi+0x8]
  6b:	48 85 db             	test   rbx,rbx
  6e:	48 89 44 24 18       	mov    QWORD PTR [rsp+0x18],rax
  73:	4c 89 8c 24 90 00 00 	mov    QWORD PTR [rsp+0x90],r9
  7a:	00 
  7b:	0f 84 97 00 00 00    	je     0x118
  81:	48 83 e2 fc          	and    rdx,0xfffffffffffffffc
  85:	41 8b 14 11          	mov    edx,DWORD PTR [r9+rdx*1]
  89:	48 83 c1 fc          	add    rcx,0xfffffffffffffffc
  8d:	48 83 e1 fc          	and    rcx,0xfffffffffffffffc
  91:	41 8b 0c 09          	mov    ecx,DWORD PTR [r9+rcx*1]
  95:	31 ed                	xor    ebp,ebp
  97:	48 89 d8             	mov    rax,rbx
  9a:	eb 0c                	jmp    0xa8
  9c:	0f 1f 40 00          	nop    DWORD PTR [rax+0x0]
  a0:	48 89 f0             	mov    rax,rsi
  a3:	48 39 c5             	cmp    rbp,rax
  a6:	73 32                	jae    0xda
  a8:	48 8d 34 28          	lea    rsi,[rax+rbp*1]
  ac:	48 d1 ee             	shr    rsi,1
  af:	41 39 14 b2          	cmp    DWORD PTR [r10+rsi*4],edx
  b3:	7d eb                	jge    0xa0
  b5:	48 83 c6 01          	add    rsi,0x1
  b9:	48 89 f5             	mov    rbp,rsi
  bc:	eb e5                	jmp    0xa3
  be:	45 31 f6             	xor    r14d,r14d
  c1:	4c 89 b7 a8 01 00 00 	mov    QWORD PTR [rdi+0x1a8],r14
  c8:	48 81 c4 d8 00 00 00 	add    rsp,0xd8
  cf:	5b                   	pop    rbx
  d0:	41 5c                	pop    r12
  d2:	41 5d                	pop    r13
  d4:	41 5e                	pop    r14
  d6:	41 5f                	pop    r15
  d8:	5d                   	pop    rbp
  d9:	c3                   	ret
  da:	48 85 db             	test   rbx,rbx
  dd:	74 3b                	je     0x11a
  df:	31 d2                	xor    edx,edx
  e1:	eb 16                	jmp    0xf9
  e3:	66 2e 0f 1f 84 00 00 	cs nop WORD PTR [rax+rax*1+0x0]
  ea:	00 00 00 
  ed:	0f 1f 00             	nop    DWORD PTR [rax]
  f0:	48 83 c2 01          	add    rdx,0x1
  f4:	48 39 da             	cmp    rdx,rbx
  f7:	73 1a                	jae    0x113
  f9:	48 89 d0             	mov    rax,rdx
  fc:	48 01 da             	add    rdx,rbx
  ff:	48 d1 ea             	shr    rdx,1
 102:	41 39 0c 92          	cmp    DWORD PTR [r10+rdx*4],ecx
 106:	7e e8                	jle    0xf0
 108:	48 89 d3             	mov    rbx,rdx
 10b:	48 89 c2             	mov    rdx,rax
 10e:	48 39 da             	cmp    rdx,rbx
 111:	72 e6                	jb     0xf9
 113:	49 89 d1             	mov    r9,rdx
 116:	eb 05                	jmp    0x11d
 118:	31 ed                	xor    ebp,ebp
 11a:	45 31 c9             	xor    r9d,r9d
 11d:	4c 89 c6             	mov    rsi,r8
 120:	48 8b 87 60 01 00 00 	mov    rax,QWORD PTR [rdi+0x160]
 127:	48 89 84 24 88 00 00 	mov    QWORD PTR [rsp+0x88],rax
 12e:	00 
 12f:	4c 8b a7 68 01 00 00 	mov    r12,QWORD PTR [rdi+0x168]
 136:	48 8b 9f 78 01 00 00 	mov    rbx,QWORD PTR [rdi+0x178]
 13d:	48 8b 87 a0 01 00 00 	mov    rax,QWORD PTR [rdi+0x1a0]
 144:	48 89 84 24 80 00 00 	mov    QWORD PTR [rsp+0x80],rax
 14b:	00 
 14c:	48 8b 4f 60          	mov    rcx,QWORD PTR [rdi+0x60]
 150:	48 8b 57 68          	mov    rdx,QWORD PTR [rdi+0x68]
 154:	4c 8b 47 20          	mov    r8,QWORD PTR [rdi+0x20]
 158:	48 8b 47 40          	mov    rax,QWORD PTR [rdi+0x40]
 15c:	48 89 44 24 40       	mov    QWORD PTR [rsp+0x40],rax
 161:	48 8b 87 80 00 00 00 	mov    rax,QWORD PTR [rdi+0x80]
 168:	48 89 44 24 78       	mov    QWORD PTR [rsp+0x78],rax
 16d:	48 8b 87 88 00 00 00 	mov    rax,QWORD PTR [rdi+0x88]
 174:	48 89 44 24 70       	mov    QWORD PTR [rsp+0x70],rax
 179:	4c 8b af 90 00 00 00 	mov    r13,QWORD PTR [rdi+0x90]
 180:	4c 8b bf 98 00 00 00 	mov    r15,QWORD PTR [rdi+0x98]
 187:	48 8d 04 b5 00 00 00 	lea    rax,[rsi*4+0x0]
 18e:	00 
 18f:	48 89 44 24 30       	mov    QWORD PTR [rsp+0x30],rax
 194:	48 b8 00 20 30 da 86 	movabs rax,0x7f86da302000
 19b:	7f 00 00 
 19e:	66 0f 6f 18          	movdqa xmm3,XMMWORD PTR [rax]
 1a2:	48 b8 10 20 30 da 86 	movabs rax,0x7f86da302010
 1a9:	7f 00 00 
 1ac:	f2 0f 10 20          	movsd  xmm4,QWORD PTR [rax]
 1b0:	0f 57 ed             	xorps  xmm5,xmm5
 1b3:	45 31 f6             	xor    r14d,r14d
 1b6:	48 89 7c 24 68       	mov    QWORD PTR [rsp+0x68],rdi
 1bb:	48 8b 44 24 18       	mov    rax,QWORD PTR [rsp+0x18]
 1c0:	4c 89 54 24 08       	mov    QWORD PTR [rsp+0x8],r10
 1c5:	4c 89 4c 24 10       	mov    QWORD PTR [rsp+0x10],r9
 1ca:	48 89 5c 24 38       	mov    QWORD PTR [rsp+0x38],rbx
 1cf:	48 89 4c 24 60       	mov    QWORD PTR [rsp+0x60],rcx
 1d4:	48 89 54 24 58       	mov    QWORD PTR [rsp+0x58],rdx
 1d9:	4c 89 44 24 50       	mov    QWORD PTR [rsp+0x50],r8
 1de:	66 0f 7f 9c 24 c0 00 	movdqa XMMWORD PTR [rsp+0xc0],xmm3
 1e5:	00 00 
 1e7:	f2 0f 11 64 24 48    	movsd  QWORD PTR [rsp+0x48],xmm4
 1ed:	eb 1e                	jmp    0x20d
 1ef:	90                   	nop
 1f0:	48 83 c6 20          	add    rsi,0x20
 1f4:	48 83 6c 24 30 80    	sub    QWORD PTR [rsp+0x30],0xffffffffffffff80
 1fa:	48 8b 44 24 18       	mov    rax,QWORD PTR [rsp+0x18]
 1ff:	48 39 f0             	cmp    rax,rsi
 202:	48 8b 7c 24 68       	mov    rdi,QWORD PTR [rsp+0x68]
 207:	0f 86 b4 fe ff ff    	jbe    0xc1
 20d:	48 29 f0             	sub    rax,rsi
 210:	48 83 f8 1f          	cmp    rax,0x1f
 214:	48 89 74 24 20       	mov    QWORD PTR [rsp+0x20],rsi
 219:	76 35                	jbe    0x250
 21b:	ba f3 23 00 00       	mov    edx,0x23f3
 220:	b9 02 00 00 00       	mov    ecx,0x2
 225:	48 b8 d0 95 93 5d 7d 	movabs rax,0x557d5d9395d0
 22c:	55 00 00 
 22f:	ff d0                	call   rax
 231:	0f 57 ed             	xorps  xmm5,xmm5
 234:	f2 0f 10 64 24 48    	movsd  xmm4,QWORD PTR [rsp+0x48]
 23a:	66 0f 6f 9c 24 c0 00 	movdqa xmm3,XMMWORD PTR [rsp+0xc0]
 241:	00 00 
 243:	48 8b 74 24 20       	mov    rsi,QWORD PTR [rsp+0x20]
 248:	e9 a8 00 00 00       	jmp    0x2f5
 24d:	0f 1f 00             	nop    DWORD PTR [rax]
 250:	48 8b 47 70          	mov    rax,QWORD PTR [rdi+0x70]
 254:	48 89 04 24          	mov    QWORD PTR [rsp],rax
 258:	48 8b 47 78          	mov    rax,QWORD PTR [rdi+0x78]
 25c:	48 89 44 24 28       	mov    QWORD PTR [rsp+0x28],rax
 261:	48 8b 5c 24 30       	mov    rbx,QWORD PTR [rsp+0x30]
 266:	31 c9                	xor    ecx,ecx
 268:	31 c0                	xor    eax,eax
 26a:	4c 8b 5c 24 60       	mov    r11,QWORD PTR [rsp+0x60]
 26f:	4c 8b 4c 24 58       	mov    r9,QWORD PTR [rsp+0x58]
 274:	4c 8b 44 24 50       	mov    r8,QWORD PTR [rsp+0x50]
 279:	0f 1f 80 00 00 00 00 	nop    DWORD PTR [rax+0x0]
 280:	48 8d 3c 0e          	lea    rdi,[rsi+rcx*1]
 284:	48 3b 7c 24 18       	cmp    rdi,QWORD PTR [rsp+0x18]
 289:	0f 92 c2             	setb   dl
 28c:	bf 00 00 00 00       	mov    edi,0x0
 291:	48 0f 42 fb          	cmovb  rdi,rbx
 295:	41 81 3c 38 f3 23 00 	cmp    DWORD PTR [r8+rdi*1],0x23f3
 29c:	00 
 29d:	49 89 c2             	mov    r10,rax
 2a0:	0f 9c c0             	setl   al
 2a3:	20 d0                	and    al,dl
 2a5:	49 63 14 3b          	movsxd rdx,DWORD PTR [r11+rdi*1]
 2a9:	48 2b 14 24          	sub    rdx,QWORD PTR [rsp]
 2ad:	48 3b 54 24 28       	cmp    rdx,QWORD PTR [rsp+0x28]
 2b2:	40 0f 92 c6          	setb   sil
 2b6:	bf 00 00 00 00       	mov    edi,0x0
 2bb:	48 0f 43 d7          	cmovae rdx,rdi
 2bf:	48 89 d7             	mov    rdi,rdx
 2c2:	48 c1 ef 06          	shr    rdi,0x6
 2c6:	49 8b 3c f9          	mov    rdi,QWORD PTR [r9+rdi*8]
 2ca:	48 0f a3 d7          	bt     rdi,rdx
 2ce:	0f 92 c2             	setb   dl
 2d1:	40 20 f2             	and    dl,sil
 2d4:	20 c2                	and    dl,al
 2d6:	0f b6 c2             	movzx  eax,dl
 2d9:	48 8b 74 24 20       	mov    rsi,QWORD PTR [rsp+0x20]
 2de:	48 d3 e0             	shl    rax,cl
 2e1:	49 09 c2             	or     r10,rax
 2e4:	4c 89 d0             	mov    rax,r10
 2e7:	48 83 c1 01          	add    rcx,0x1
 2eb:	48 83 c3 04          	add    rbx,0x4
 2ef:	48 83 f9 20          	cmp    rcx,0x20
 2f3:	75 8b                	jne    0x280
 2f5:	48 85 c0             	test   rax,rax
 2f8:	4c 8b 54 24 08       	mov    r10,QWORD PTR [rsp+0x8]
 2fd:	48 8b 7c 24 10       	mov    rdi,QWORD PTR [rsp+0x10]
 302:	48 8b 5c 24 38       	mov    rbx,QWORD PTR [rsp+0x38]
 307:	41 b9 00 00 00 00    	mov    r9d,0x0
 30d:	75 2b                	jne    0x33a
 30f:	e9 dc fe ff ff       	jmp    0x1f0
 314:	66 2e 0f 1f 84 00 00 	cs nop WORD PTR [rax+rax*1+0x0]
 31b:	00 00 00 
 31e:	66 90                	xchg   ax,ax
 320:	49 83 c6 01          	add    r14,0x1
 324:	48 8b 84 24 98 00 00 	mov    rax,QWORD PTR [rsp+0x98]
 32b:	00 
 32c:	48 85 c0             	test   rax,rax
 32f:	48 8b 74 24 20       	mov    rsi,QWORD PTR [rsp+0x20]
 334:	0f 84 b6 fe ff ff    	je     0x1f0
 33a:	48 0f bc c8          	bsf    rcx,rax
 33e:	48 8d 50 ff          	lea    rdx,[rax-0x1]
 342:	48 21 c2             	and    rdx,rax
 345:	48 89 94 24 98 00 00 	mov    QWORD PTR [rsp+0x98],rdx
 34c:	00 
 34d:	48 01 f1             	add    rcx,rsi
 350:	48 8b 84 24 90 00 00 	mov    rax,QWORD PTR [rsp+0x90]
 357:	00 
 358:	8b 34 88             	mov    esi,DWORD PTR [rax+rcx*4]
 35b:	48 89 f8             	mov    rax,rdi
 35e:	48 29 e8             	sub    rax,rbp
 361:	89 34 24             	mov    DWORD PTR [rsp],esi
 364:	66 2e 0f 1f 84 00 00 	cs nop WORD PTR [rax+rax*1+0x0]
 36b:	00 00 00 
 36e:	66 90                	xchg   ax,ax
 370:	48 83 f8 08          	cmp    rax,0x8
 374:	72 4c                	jb     0x3c2
 376:	48 8d 55 08          	lea    rdx,[rbp+0x8]
 37a:	48 83 c0 f8          	add    rax,0xfffffffffffffff8
 37e:	41 39 74 aa 1c       	cmp    DWORD PTR [r10+rbp*4+0x1c],esi
 383:	48 89 d5             	mov    rbp,rdx
 386:	7c e8                	jl     0x370
 388:	31 c0                	xor    eax,eax
 38a:	41 39 74 92 ec       	cmp    DWORD PTR [r10+rdx*4-0x14],esi
 38f:	0f 9c c0             	setl   al
 392:	4c 8d 5c 82 f8       	lea    r11,[rdx+rax*4-0x8]
 397:	48 89 fd             	mov    rbp,rdi
 39a:	48 8d 3c 82          	lea    rdi,[rdx+rax*4]
 39e:	8b 34 24             	mov    esi,DWORD PTR [rsp]
 3a1:	41 39 74 ba e4       	cmp    DWORD PTR [r10+rdi*4-0x1c],esi
 3a6:	48 89 ef             	mov    rdi,rbp
 3a9:	48 8d 44 82 fa       	lea    rax,[rdx+rax*4-0x6]
 3ae:	49 0f 4d c3          	cmovge rax,r11
 3b2:	8b 34 24             	mov    esi,DWORD PTR [rsp]
 3b5:	31 ed                	xor    ebp,ebp
 3b7:	41 39 34 82          	cmp    DWORD PTR [r10+rax*4],esi
 3bb:	40 0f 9c c5          	setl   bpl
 3bf:	48 01 c5             	add    rbp,rax
 3c2:	48 39 fd             	cmp    rbp,rdi
 3c5:	73 1b                	jae    0x3e2
 3c7:	66 0f 1f 84 00 00 00 	nop    WORD PTR [rax+rax*1+0x0]
 3ce:	00 00 
 3d0:	41 39 34 aa          	cmp    DWORD PTR [r10+rbp*4],esi
 3d4:	7d 0c                	jge    0x3e2
 3d6:	48 83 c5 01          	add    rbp,0x1
 3da:	48 39 ef             	cmp    rdi,rbp
 3dd:	75 f1                	jne    0x3d0
 3df:	48 89 fd             	mov    rbp,rdi
 3e2:	48 8b 84 24 88 00 00 	mov    rax,QWORD PTR [rsp+0x88]
 3e9:	00 
 3ea:	42 89 34 b0          	mov    DWORD PTR [rax+r14*4],esi
 3ee:	48 8b 44 24 78       	mov    rax,QWORD PTR [rsp+0x78]
 3f3:	8b 04 88             	mov    eax,DWORD PTR [rax+rcx*4]
 3f6:	4b 8d 14 36          	lea    rdx,[r14+r14*1]
 3fa:	48 8b b4 24 80 00 00 	mov    rsi,QWORD PTR [rsp+0x80]
 401:	00 
 402:	42 89 04 f6          	mov    DWORD PTR [rsi+r14*8],eax
 406:	48 8b 44 24 70       	mov    rax,QWORD PTR [rsp+0x70]
 40b:	8b 04 88             	mov    eax,DWORD PTR [rax+rcx*4]
 40e:	42 89 44 f6 04       	mov    DWORD PTR [rsi+r14*8+0x4],eax
 413:	8b 34 24             	mov    esi,DWORD PTR [rsp]
 416:	4c 89 f0             	mov    rax,r14
 419:	48 c1 e0 04          	shl    rax,0x4
 41d:	41 0f 11 2c 04       	movups XMMWORD PTR [r12+rax*1],xmm5
 422:	42 c7 04 b3 00 00 00 	mov    DWORD PTR [rbx+r14*4],0x0
 429:	00 
 42a:	66 0f 6e c6          	movd   xmm0,esi
 42e:	66 0f 70 c0 00       	pshufd xmm0,xmm0,0x0
 433:	eb 25                	jmp    0x45a
 435:	66 2e 0f 1f 84 00 00 	cs nop WORD PTR [rax+rax*1+0x0]
 43c:	00 00 00 
 43f:	90                   	nop
 440:	4c 89 d8             	mov    rax,r11
 443:	48 f7 d0             	not    rax
 446:	48 0f bc c0          	bsf    rax,rax
 44a:	48 01 c5             	add    rbp,rax
 44d:	49 81 fb ff 00 00 00 	cmp    r11,0xff
 454:	0f 85 c6 fe ff ff    	jne    0x320
 45a:	48 89 f8             	mov    rax,rdi
 45d:	48 29 e8             	sub    rax,rbp
 460:	0f 86 ba fe ff ff    	jbe    0x320
 466:	48 83 f8 08          	cmp    rax,0x8
 46a:	72 64                	jb     0x4d0
 46c:	f3 41 0f 6f 0c aa    	movdqu xmm1,XMMWORD PTR [r10+rbp*4]
 472:	f3 41 0f 6f 54 aa 10 	movdqu xmm2,XMMWORD PTR [r10+rbp*4+0x10]
 479:	66 0f 76 d0          	pcmpeqd xmm2,xmm0
 47d:	66 0f 76 c8          	pcmpeqd xmm1,xmm0
 481:	66 0f 6b ca          	packssdw xmm1,xmm2
 485:	66 0f 63 c9          	packsswb xmm1,xmm1
 489:	66 0f d7 c1          	pmovmskb eax,xmm1
 48d:	44 0f b6 d8          	movzx  r11d,al
 491:	48 8b 44 24 40       	mov    rax,QWORD PTR [rsp+0x40]
 496:	f3 0f 6f 0c a8       	movdqu xmm1,XMMWORD PTR [rax+rbp*4]
 49b:	f3 0f 6f 54 a8 10    	movdqu xmm2,XMMWORD PTR [rax+rbp*4+0x10]
 4a1:	66 0f 66 d3          	pcmpgtd xmm2,xmm3
 4a5:	66 0f 66 cb          	pcmpgtd xmm1,xmm3
 4a9:	66 0f 6b ca          	packssdw xmm1,xmm2
 4ad:	66 0f 63 c9          	packsswb xmm1,xmm1
 4b1:	66 0f d7 c1          	pmovmskb eax,xmm1
 4b5:	0f b6 c8             	movzx  ecx,al
 4b8:	4c 21 d9             	and    rcx,r11
 4bb:	0f 85 b1 02 00 00    	jne    0x772
 4c1:	e9 5a 02 00 00       	jmp    0x720
 4c6:	66 2e 0f 1f 84 00 00 	cs nop WORD PTR [rax+rax*1+0x0]
 4cd:	00 00 00 
 4d0:	31 c0                	xor    eax,eax
 4d2:	41 39 34 aa          	cmp    DWORD PTR [r10+rbp*4],esi
 4d6:	0f 94 c0             	sete   al
 4d9:	48 8d 4d 01          	lea    rcx,[rbp+0x1]
 4dd:	48 39 f9             	cmp    rcx,rdi
 4e0:	0f 92 c1             	setb   cl
 4e3:	48 8d 1c ad 04 00 00 	lea    rbx,[rbp*4+0x4]
 4ea:	00 
 4eb:	49 0f 43 d9          	cmovae rbx,r9
 4ef:	48 89 5c 24 28       	mov    QWORD PTR [rsp+0x28],rbx
 4f4:	41 39 34 1a          	cmp    DWORD PTR [r10+rbx*1],esi
 4f8:	0f 94 c3             	sete   bl
 4fb:	20 cb                	and    bl,cl
 4fd:	0f b6 cb             	movzx  ecx,bl
 500:	48 8d 04 48          	lea    rax,[rax+rcx*2]
 504:	48 8d 4d 02          	lea    rcx,[rbp+0x2]
 508:	48 39 f9             	cmp    rcx,rdi
 50b:	0f 92 c1             	setb   cl
 50e:	48 8d 1c ad 08 00 00 	lea    rbx,[rbp*4+0x8]
 515:	00 
 516:	49 0f 43 d9          	cmovae rbx,r9
 51a:	48 89 9c 24 b8 00 00 	mov    QWORD PTR [rsp+0xb8],rbx
 521:	00 
 522:	41 39 34 1a          	cmp    DWORD PTR [r10+rbx*1],esi
 526:	0f 94 c3             	sete   bl
 529:	20 cb                	and    bl,cl
 52b:	0f b6 cb             	movzx  ecx,bl
 52e:	4c 8d 1c 88          	lea    r11,[rax+rcx*4]
 532:	48 8d 4d 03          	lea    rcx,[rbp+0x3]
 536:	48 39 f9             	cmp    rcx,rdi
 539:	0f 92 c1             	setb   cl
 53c:	48 8d 04 ad 0c 00 00 	lea    rax,[rbp*4+0xc]
 543:	00 
 544:	49 0f 43 c1          	cmovae rax,r9
 548:	48 89 84 24 b0 00 00 	mov    QWORD PTR [rsp+0xb0],rax
 54f:	00 
 550:	41 39 34 02          	cmp    DWORD PTR [r10+rax*1],esi
 554:	0f 94 c3             	sete   bl
 557:	20 cb                	and    bl,cl
 559:	44 0f b6 c3          	movzx  r8d,bl
 55d:	48 8d 4d 04          	lea    rcx,[rbp+0x4]
 561:	48 39 f9             	cmp    rcx,rdi
 564:	48 8d 34 ad 10 00 00 	lea    rsi,[rbp*4+0x10]
 56b:	00 
 56c:	49 0f 43 f1          	cmovae rsi,r9
 570:	48 89 b4 24 a8 00 00 	mov    QWORD PTR [rsp+0xa8],rsi
 577:	00 
 578:	0f 92 c3             	setb   bl
 57b:	48 8b 44 24 08       	mov    rax,QWORD PTR [rsp+0x8]
 580:	8b 0c 24             	mov    ecx,DWORD PTR [rsp]
 583:	39 0c 30             	cmp    DWORD PTR [rax+rsi*1],ecx
 586:	0f 94 c0             	sete   al
 589:	20 d8                	and    al,bl
 58b:	0f b6 c0             	movzx  eax,al
 58e:	48 c1 e0 04          	shl    rax,0x4
 592:	48 89 f9             	mov    rcx,rdi
 595:	48 8d 7d 05          	lea    rdi,[rbp+0x5]
 599:	48 39 cf             	cmp    rdi,rcx
 59c:	48 8d 34 ad 14 00 00 	lea    rsi,[rbp*4+0x14]
 5a3:	00 
 5a4:	49 0f 43 f1          	cmovae rsi,r9
 5a8:	48 89 b4 24 a0 00 00 	mov    QWORD PTR [rsp+0xa0],rsi
 5af:	00 
 5b0:	0f 92 c3             	setb   bl
 5b3:	48 8b 4c 24 08       	mov    rcx,QWORD PTR [rsp+0x8]
 5b8:	8b 3c 24             	mov    edi,DWORD PTR [rsp]
 5bb:	39 3c 31             	cmp    DWORD PTR [rcx+rsi*1],edi
 5be:	0f 94 c1             	sete   cl
 5c1:	20 d9                	and    cl,bl
 5c3:	0f b6 c9             	movzx  ecx,cl
 5c6:	48 c1 e1 05          	shl    rcx,0x5
 5ca:	48 09 c1             	or     rcx,rax
 5cd:	48 8d 45 06          	lea    rax,[rbp+0x6]
 5d1:	48 3b 44 24 10       	cmp    rax,QWORD PTR [rsp+0x10]
 5d6:	0f 92 c0             	setb   al
 5d9:	4c 8d 14 ad 18 00 00 	lea    r10,[rbp*4+0x18]
 5e0:	00 
 5e1:	4d 0f 43 d1          	cmovae r10,r9
 5e5:	48 8b 7c 24 08       	mov    rdi,QWORD PTR [rsp+0x8]
 5ea:	8b 1c 24             	mov    ebx,DWORD PTR [rsp]
 5ed:	42 39 1c 17          	cmp    DWORD PTR [rdi+r10*1],ebx
 5f1:	4b 8d 34 c3          	lea    rsi,[r11+r8*8]
 5f5:	0f 94 c3             	sete   bl
 5f8:	20 c3                	and    bl,al
 5fa:	0f b6 db             	movzx  ebx,bl
 5fd:	48 c1 e3 06          	shl    rbx,0x6
 601:	48 09 cb             	or     rbx,rcx
 604:	48 09 f3             	or     rbx,rsi
 607:	48 8d 45 07          	lea    rax,[rbp+0x7]
 60b:	48 3b 44 24 10       	cmp    rax,QWORD PTR [rsp+0x10]
 610:	b8 00 00 00 00       	mov    eax,0x0
 615:	4c 8d 0c ad 1c 00 00 	lea    r9,[rbp*4+0x1c]
 61c:	00 
 61d:	4c 0f 43 c8          	cmovae r9,rax
 621:	0f 92 c1             	setb   cl
 624:	48 8b 44 24 08       	mov    rax,QWORD PTR [rsp+0x8]
 629:	8b 34 24             	mov    esi,DWORD PTR [rsp]
 62c:	42 39 34 08          	cmp    DWORD PTR [rax+r9*1],esi
 630:	0f 94 c0             	sete   al
 633:	20 c8                	and    al,cl
 635:	44 0f b6 d8          	movzx  r11d,al
 639:	49 c1 e3 07          	shl    r11,0x7
 63d:	49 09 db             	or     r11,rbx
 640:	31 c0                	xor    eax,eax
 642:	4c 8b 44 24 40       	mov    r8,QWORD PTR [rsp+0x40]
 647:	41 81 3c a8 f4 23 00 	cmp    DWORD PTR [r8+rbp*4],0x23f4
 64e:	00 
 64f:	0f 9d c0             	setge  al
 652:	31 c9                	xor    ecx,ecx
 654:	48 8b 74 24 28       	mov    rsi,QWORD PTR [rsp+0x28]
 659:	41 81 3c 30 f4 23 00 	cmp    DWORD PTR [r8+rsi*1],0x23f4
 660:	00 
 661:	0f 9d c1             	setge  cl
 664:	48 8d 04 48          	lea    rax,[rax+rcx*2]
 668:	31 c9                	xor    ecx,ecx
 66a:	48 8b b4 24 b8 00 00 	mov    rsi,QWORD PTR [rsp+0xb8]
 671:	00 
 672:	41 81 3c 30 f4 23 00 	cmp    DWORD PTR [r8+rsi*1],0x23f4
 679:	00 
 67a:	0f 9d c1             	setge  cl
 67d:	31 db                	xor    ebx,ebx
 67f:	48 8b b4 24 b0 00 00 	mov    rsi,QWORD PTR [rsp+0xb0]
 686:	00 
 687:	41 81 3c 30 f4 23 00 	cmp    DWORD PTR [r8+rsi*1],0x23f4
 68e:	00 
 68f:	48 8d 04 88          	lea    rax,[rax+rcx*4]
 693:	0f 9d c3             	setge  bl
 696:	48 8d 04 d8          	lea    rax,[rax+rbx*8]
 69a:	31 ff                	xor    edi,edi
 69c:	48 8b 8c 24 a8 00 00 	mov    rcx,QWORD PTR [rsp+0xa8]
 6a3:	00 
 6a4:	41 81 3c 08 f4 23 00 	cmp    DWORD PTR [r8+rcx*1],0x23f4
 6ab:	00 
 6ac:	48 8b 4c 24 08       	mov    rcx,QWORD PTR [rsp+0x8]
 6b1:	40 0f 9d c7          	setge  dil
 6b5:	48 c1 e7 04          	shl    rdi,0x4
 6b9:	48 09 c7             	or     rdi,rax
 6bc:	31 c0                	xor    eax,eax
 6be:	48 8b b4 24 a0 00 00 	mov    rsi,QWORD PTR [rsp+0xa0]
 6c5:	00 
 6c6:	41 81 3c 30 f4 23 00 	cmp    DWORD PTR [r8+rsi*1],0x23f4
 6cd:	00 
 6ce:	0f 9d c0             	setge  al
 6d1:	48 c1 e0 05          	shl    rax,0x5
 6d5:	31 f6                	xor    esi,esi
 6d7:	43 81 3c 10 f4 23 00 	cmp    DWORD PTR [r8+r10*1],0x23f4
 6de:	00 
 6df:	49 89 ca             	mov    r10,rcx
 6e2:	48 8b 5c 24 38       	mov    rbx,QWORD PTR [rsp+0x38]
 6e7:	40 0f 9d c6          	setge  sil
 6eb:	48 c1 e6 06          	shl    rsi,0x6
 6ef:	48 09 c6             	or     rsi,rax
 6f2:	31 c9                	xor    ecx,ecx
 6f4:	43 81 3c 08 f4 23 00 	cmp    DWORD PTR [r8+r9*1],0x23f4
 6fb:	00 
 6fc:	41 b9 00 00 00 00    	mov    r9d,0x0
 702:	0f 9d c1             	setge  cl
 705:	48 c1 e1 07          	shl    rcx,0x7
 709:	48 09 f1             	or     rcx,rsi
 70c:	8b 34 24             	mov    esi,DWORD PTR [rsp]
 70f:	48 09 f9             	or     rcx,rdi
 712:	48 8b 7c 24 10       	mov    rdi,QWORD PTR [rsp+0x10]
 717:	4c 21 d9             	and    rcx,r11
 71a:	75 56                	jne    0x772
 71c:	0f 1f 40 00          	nop    DWORD PTR [rax+0x0]
 720:	49 83 fb ff          	cmp    r11,0xffffffffffffffff
 724:	0f 85 16 fd ff ff    	jne    0x440
 72a:	b8 40 00 00 00       	mov    eax,0x40
 72f:	e9 16 fd ff ff       	jmp    0x44a
 734:	66 2e 0f 1f 84 00 00 	cs nop WORD PTR [rax+rax*1+0x0]
 73b:	00 00 00 
 73e:	66 90                	xchg   ax,ax
 740:	48 0f bc c1          	bsf    rax,rcx
 744:	48 01 e8             	add    rax,rbp
 747:	66 0f 28 cc          	movapd xmm1,xmm4
 74b:	f2 41 0f 5c 0c c7    	subsd  xmm1,QWORD PTR [r15+rax*8]
 751:	f2 41 0f 59 4c c5 00 	mulsd  xmm1,QWORD PTR [r13+rax*8+0x0]
 758:	48 8d 41 ff          	lea    rax,[rcx-0x1]
 75c:	f2 41 0f 58 0c d4    	addsd  xmm1,QWORD PTR [r12+rdx*8]
 762:	f2 41 0f 11 0c d4    	movsd  QWORD PTR [r12+rdx*8],xmm1
 768:	42 83 04 b3 01       	add    DWORD PTR [rbx+r14*4],0x1
 76d:	48 21 c1             	and    rcx,rax
 770:	74 ae                	je     0x720
 772:	48 85 c9             	test   rcx,rcx
 775:	75 c9                	jne    0x740
 777:	b8 40 00 00 00       	mov    eax,0x40
 77c:	eb c6                	jmp    0x744
	...
