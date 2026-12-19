
/tmp/jitcode-sorted_merge_parallel4_buildmaskfast_vec_matchmask_blk8bin_semivec_c32_hoist.bin:     file format binary


Disassembly of section .data:

0000000000000000 <.data>:
   0:	55                   	push   rbp
   1:	41 57                	push   r15
   3:	41 56                	push   r14
   5:	41 55                	push   r13
   7:	41 54                	push   r12
   9:	53                   	push   rbx
   a:	48 81 ec e8 00 00 00 	sub    rsp,0xe8
  11:	48 89 f9             	mov    rcx,rdi
  14:	45 31 e4             	xor    r12d,r12d
  17:	48 83 bf 10 01 00 00 	cmp    QWORD PTR [rdi+0x110],0x0
  1e:	00 
  1f:	0f 84 f3 00 00 00    	je     0x118
  25:	48 83 b9 18 01 00 00 	cmp    QWORD PTR [rcx+0x118],0x0
  2c:	00 
  2d:	0f 84 e5 00 00 00    	je     0x118
  33:	48 8b 01             	mov    rax,QWORD PTR [rcx]
  36:	48 89 ce             	mov    rsi,rcx
  39:	48 8b 89 50 01 00 00 	mov    rcx,QWORD PTR [rcx+0x150]
  40:	48 89 ca             	mov    rdx,rcx
  43:	48 0f af d0          	imul   rdx,rax
  47:	48 89 d7             	mov    rdi,rdx
  4a:	48 c1 ef 02          	shr    rdi,0x2
  4e:	48 83 c1 01          	add    rcx,0x1
  52:	48 0f af c8          	imul   rcx,rax
  56:	48 89 c8             	mov    rax,rcx
  59:	48 c1 e8 02          	shr    rax,0x2
  5d:	48 39 c7             	cmp    rdi,rax
  60:	0f 83 ac 00 00 00    	jae    0x112
  66:	49 89 f8             	mov    r8,rdi
  69:	48 89 44 24 18       	mov    QWORD PTR [rsp+0x18],rax
  6e:	48 8b 5e 10          	mov    rbx,QWORD PTR [rsi+0x10]
  72:	48 8b 46 18          	mov    rax,QWORD PTR [rsi+0x18]
  76:	48 89 44 24 10       	mov    QWORD PTR [rsp+0x10],rax
  7b:	48 89 74 24 08       	mov    QWORD PTR [rsp+0x8],rsi
  80:	48 8b 46 08          	mov    rax,QWORD PTR [rsi+0x8]
  84:	48 85 c0             	test   rax,rax
  87:	48 89 9c 24 a0 00 00 	mov    QWORD PTR [rsp+0xa0],rbx
  8e:	00 
  8f:	0f 84 9c 00 00 00    	je     0x131
  95:	48 83 e2 fc          	and    rdx,0xfffffffffffffffc
  99:	8b 14 13             	mov    edx,DWORD PTR [rbx+rdx*1]
  9c:	48 83 c1 fc          	add    rcx,0xfffffffffffffffc
  a0:	48 83 e1 fc          	and    rcx,0xfffffffffffffffc
  a4:	8b 0c 0b             	mov    ecx,DWORD PTR [rbx+rcx*1]
  a7:	45 31 f6             	xor    r14d,r14d
  aa:	48 89 c6             	mov    rsi,rax
  ad:	48 8b 6c 24 10       	mov    rbp,QWORD PTR [rsp+0x10]
  b2:	eb 14                	jmp    0xc8
  b4:	66 2e 0f 1f 84 00 00 	cs nop WORD PTR [rax+rax*1+0x0]
  bb:	00 00 00 
  be:	66 90                	xchg   ax,ax
  c0:	48 89 fe             	mov    rsi,rdi
  c3:	49 39 f6             	cmp    r14,rsi
  c6:	73 19                	jae    0xe1
  c8:	4a 8d 3c 36          	lea    rdi,[rsi+r14*1]
  cc:	48 d1 ef             	shr    rdi,1
  cf:	39 54 bd 00          	cmp    DWORD PTR [rbp+rdi*4+0x0],edx
  d3:	7d eb                	jge    0xc0
  d5:	48 83 c7 01          	add    rdi,0x1
  d9:	49 89 fe             	mov    r14,rdi
  dc:	49 39 f6             	cmp    r14,rsi
  df:	72 e7                	jb     0xc8
  e1:	48 85 c0             	test   rax,rax
  e4:	74 4e                	je     0x134
  e6:	45 31 c9             	xor    r9d,r9d
  e9:	48 8b 74 24 10       	mov    rsi,QWORD PTR [rsp+0x10]
  ee:	eb 0c                	jmp    0xfc
  f0:	48 83 c2 01          	add    rdx,0x1
  f4:	49 89 d1             	mov    r9,rdx
  f7:	49 39 c1             	cmp    r9,rax
  fa:	73 3b                	jae    0x137
  fc:	4a 8d 14 08          	lea    rdx,[rax+r9*1]
 100:	48 d1 ea             	shr    rdx,1
 103:	39 0c 96             	cmp    DWORD PTR [rsi+rdx*4],ecx
 106:	7e e8                	jle    0xf0
 108:	48 89 d0             	mov    rax,rdx
 10b:	49 39 c1             	cmp    r9,rax
 10e:	72 ec                	jb     0xfc
 110:	eb 25                	jmp    0x137
 112:	45 31 e4             	xor    r12d,r12d
 115:	48 89 f1             	mov    rcx,rsi
 118:	4c 89 a1 a8 01 00 00 	mov    QWORD PTR [rcx+0x1a8],r12
 11f:	48 81 c4 e8 00 00 00 	add    rsp,0xe8
 126:	5b                   	pop    rbx
 127:	41 5c                	pop    r12
 129:	41 5d                	pop    r13
 12b:	41 5e                	pop    r14
 12d:	41 5f                	pop    r15
 12f:	5d                   	pop    rbp
 130:	c3                   	ret
 131:	45 31 f6             	xor    r14d,r14d
 134:	45 31 c9             	xor    r9d,r9d
 137:	48 8b 4c 24 08       	mov    rcx,QWORD PTR [rsp+0x8]
 13c:	4c 89 c2             	mov    rdx,r8
 13f:	48 8b 81 60 01 00 00 	mov    rax,QWORD PTR [rcx+0x160]
 146:	48 89 84 24 98 00 00 	mov    QWORD PTR [rsp+0x98],rax
 14d:	00 
 14e:	4c 8b a9 68 01 00 00 	mov    r13,QWORD PTR [rcx+0x168]
 155:	4c 8b 91 78 01 00 00 	mov    r10,QWORD PTR [rcx+0x178]
 15c:	48 8b 81 a0 01 00 00 	mov    rax,QWORD PTR [rcx+0x1a0]
 163:	48 89 84 24 90 00 00 	mov    QWORD PTR [rsp+0x90],rax
 16a:	00 
 16b:	48 8b 59 60          	mov    rbx,QWORD PTR [rcx+0x60]
 16f:	48 8b 71 68          	mov    rsi,QWORD PTR [rcx+0x68]
 173:	4c 8b 41 20          	mov    r8,QWORD PTR [rcx+0x20]
 177:	48 8b 41 40          	mov    rax,QWORD PTR [rcx+0x40]
 17b:	48 89 44 24 68       	mov    QWORD PTR [rsp+0x68],rax
 180:	48 8b 81 80 00 00 00 	mov    rax,QWORD PTR [rcx+0x80]
 187:	48 89 84 24 88 00 00 	mov    QWORD PTR [rsp+0x88],rax
 18e:	00 
 18f:	48 8b 81 88 00 00 00 	mov    rax,QWORD PTR [rcx+0x88]
 196:	48 89 84 24 80 00 00 	mov    QWORD PTR [rsp+0x80],rax
 19d:	00 
 19e:	48 8b a9 90 00 00 00 	mov    rbp,QWORD PTR [rcx+0x90]
 1a5:	4c 8b b9 98 00 00 00 	mov    r15,QWORD PTR [rcx+0x98]
 1ac:	48 8d 04 95 00 00 00 	lea    rax,[rdx*4+0x0]
 1b3:	00 
 1b4:	48 89 44 24 40       	mov    QWORD PTR [rsp+0x40],rax
 1b9:	48 b8 00 10 51 92 ff 	movabs rax,0x7eff92511000
 1c0:	7e 00 00 
 1c3:	66 0f 6f 28          	movdqa xmm5,XMMWORD PTR [rax]
 1c7:	48 b8 10 10 51 92 ff 	movabs rax,0x7eff92511010
 1ce:	7e 00 00 
 1d1:	f2 0f 10 18          	movsd  xmm3,QWORD PTR [rax]
 1d5:	66 0f ef e4          	pxor   xmm4,xmm4
 1d9:	45 31 e4             	xor    r12d,r12d
 1dc:	48 8b 44 24 18       	mov    rax,QWORD PTR [rsp+0x18]
 1e1:	4c 89 54 24 58       	mov    QWORD PTR [rsp+0x58],r10
 1e6:	4c 89 4c 24 28       	mov    QWORD PTR [rsp+0x28],r9
 1eb:	48 89 5c 24 78       	mov    QWORD PTR [rsp+0x78],rbx
 1f0:	48 89 74 24 50       	mov    QWORD PTR [rsp+0x50],rsi
 1f5:	4c 89 44 24 48       	mov    QWORD PTR [rsp+0x48],r8
 1fa:	48 89 6c 24 60       	mov    QWORD PTR [rsp+0x60],rbp
 1ff:	66 0f 7f ac 24 d0 00 	movdqa XMMWORD PTR [rsp+0xd0],xmm5
 206:	00 00 
 208:	f2 0f 11 5c 24 70    	movsd  QWORD PTR [rsp+0x70],xmm3
 20e:	4c 89 bc 24 b0 00 00 	mov    QWORD PTR [rsp+0xb0],r15
 215:	00 
 216:	eb 34                	jmp    0x24c
 218:	0f 1f 84 00 00 00 00 	nop    DWORD PTR [rax+rax*1+0x0]
 21f:	00 
 220:	48 83 c2 20          	add    rdx,0x20
 224:	48 83 6c 24 40 80    	sub    QWORD PTR [rsp+0x40],0xffffffffffffff80
 22a:	48 8b 44 24 18       	mov    rax,QWORD PTR [rsp+0x18]
 22f:	48 39 d0             	cmp    rax,rdx
 232:	48 8b 4c 24 08       	mov    rcx,QWORD PTR [rsp+0x8]
 237:	48 8b 5c 24 78       	mov    rbx,QWORD PTR [rsp+0x78]
 23c:	48 8b 74 24 50       	mov    rsi,QWORD PTR [rsp+0x50]
 241:	4c 8b 44 24 48       	mov    r8,QWORD PTR [rsp+0x48]
 246:	0f 86 cc fe ff ff    	jbe    0x118
 24c:	48 29 d0             	sub    rax,rdx
 24f:	48 83 f8 1f          	cmp    rax,0x1f
 253:	48 89 54 24 20       	mov    QWORD PTR [rsp+0x20],rdx
 258:	0f 86 e2 00 00 00    	jbe    0x340
 25e:	f3 41 0f 6f 04 90    	movdqu xmm0,XMMWORD PTR [r8+rdx*4]
 264:	f3 41 0f 6f 4c 90 10 	movdqu xmm1,XMMWORD PTR [r8+rdx*4+0x10]
 26b:	f3 41 0f 6f 54 90 20 	movdqu xmm2,XMMWORD PTR [r8+rdx*4+0x20]
 272:	f3 41 0f 6f 5c 90 30 	movdqu xmm3,XMMWORD PTR [r8+rdx*4+0x30]
 279:	66 0f 6f e5          	movdqa xmm4,xmm5
 27d:	66 0f 66 e3          	pcmpgtd xmm4,xmm3
 281:	66 0f 6f dd          	movdqa xmm3,xmm5
 285:	66 0f 66 da          	pcmpgtd xmm3,xmm2
 289:	66 0f 6b dc          	packssdw xmm3,xmm4
 28d:	66 0f 6f d5          	movdqa xmm2,xmm5
 291:	66 0f 66 d1          	pcmpgtd xmm2,xmm1
 295:	66 0f 6f cd          	movdqa xmm1,xmm5
 299:	66 0f 66 c8          	pcmpgtd xmm1,xmm0
 29d:	66 0f 6b ca          	packssdw xmm1,xmm2
 2a1:	66 0f 63 cb          	packsswb xmm1,xmm3
 2a5:	66 0f d7 c1          	pmovmskb eax,xmm1
 2a9:	f3 41 0f 6f 44 90 40 	movdqu xmm0,XMMWORD PTR [r8+rdx*4+0x40]
 2b0:	f3 41 0f 6f 4c 90 50 	movdqu xmm1,XMMWORD PTR [r8+rdx*4+0x50]
 2b7:	f3 41 0f 6f 54 90 60 	movdqu xmm2,XMMWORD PTR [r8+rdx*4+0x60]
 2be:	f3 41 0f 6f 5c 90 70 	movdqu xmm3,XMMWORD PTR [r8+rdx*4+0x70]
 2c5:	66 0f 6f e5          	movdqa xmm4,xmm5
 2c9:	66 0f 66 e3          	pcmpgtd xmm4,xmm3
 2cd:	66 0f 6f dd          	movdqa xmm3,xmm5
 2d1:	66 0f 66 da          	pcmpgtd xmm3,xmm2
 2d5:	66 0f 6b dc          	packssdw xmm3,xmm4
 2d9:	66 0f 6f d5          	movdqa xmm2,xmm5
 2dd:	66 0f 66 d1          	pcmpgtd xmm2,xmm1
 2e1:	66 0f 6f cd          	movdqa xmm1,xmm5
 2e5:	66 0f 66 c8          	pcmpgtd xmm1,xmm0
 2e9:	66 0f 6b ca          	packssdw xmm1,xmm2
 2ed:	66 0f 63 cb          	packsswb xmm1,xmm3
 2f1:	66 0f d7 e9          	pmovmskb ebp,xmm1
 2f5:	c1 e5 10             	shl    ebp,0x10
 2f8:	09 c5                	or     ebp,eax
 2fa:	48 8d 3c 93          	lea    rdi,[rbx+rdx*4]
 2fe:	48 8b 51 70          	mov    rdx,QWORD PTR [rcx+0x70]
 302:	48 8b 49 78          	mov    rcx,QWORD PTR [rcx+0x78]
 306:	48 b8 c0 e5 e8 bd 7f 	movabs rax,0x557fbde8e5c0
 30d:	55 00 00 
 310:	ff d0                	call   rax
 312:	66 0f ef e4          	pxor   xmm4,xmm4
 316:	f2 0f 10 5c 24 70    	movsd  xmm3,QWORD PTR [rsp+0x70]
 31c:	66 0f 6f ac 24 d0 00 	movdqa xmm5,XMMWORD PTR [rsp+0xd0]
 323:	00 00 
 325:	4c 8b 54 24 58       	mov    r10,QWORD PTR [rsp+0x58]
 32a:	48 8b 54 24 20       	mov    rdx,QWORD PTR [rsp+0x20]
 32f:	49 89 c0             	mov    r8,rax
 332:	41 21 e8             	and    r8d,ebp
 335:	e9 ad 00 00 00       	jmp    0x3e7
 33a:	66 0f 1f 44 00 00    	nop    WORD PTR [rax+rax*1+0x0]
 340:	48 8b 41 70          	mov    rax,QWORD PTR [rcx+0x70]
 344:	48 89 44 24 38       	mov    QWORD PTR [rsp+0x38],rax
 349:	48 8b 41 78          	mov    rax,QWORD PTR [rcx+0x78]
 34d:	48 89 44 24 30       	mov    QWORD PTR [rsp+0x30],rax
 352:	49 89 db             	mov    r11,rbx
 355:	48 8b 74 24 40       	mov    rsi,QWORD PTR [rsp+0x40]
 35a:	31 c9                	xor    ecx,ecx
 35c:	45 31 c0             	xor    r8d,r8d
 35f:	48 8b 5c 24 18       	mov    rbx,QWORD PTR [rsp+0x18]
 364:	66 2e 0f 1f 84 00 00 	cs nop WORD PTR [rax+rax*1+0x0]
 36b:	00 00 00 
 36e:	66 90                	xchg   ax,ax
 370:	48 8d 3c 0a          	lea    rdi,[rdx+rcx*1]
 374:	48 39 df             	cmp    rdi,rbx
 377:	0f 92 c0             	setb   al
 37a:	bf 00 00 00 00       	mov    edi,0x0
 37f:	48 0f 42 fe          	cmovb  rdi,rsi
 383:	48 8b 54 24 48       	mov    rdx,QWORD PTR [rsp+0x48]
 388:	81 3c 3a f3 23 00 00 	cmp    DWORD PTR [rdx+rdi*1],0x23f3
 38f:	0f 9c c2             	setl   dl
 392:	20 c2                	and    dl,al
 394:	49 63 2c 3b          	movsxd rbp,DWORD PTR [r11+rdi*1]
 398:	48 2b 6c 24 38       	sub    rbp,QWORD PTR [rsp+0x38]
 39d:	48 3b 6c 24 30       	cmp    rbp,QWORD PTR [rsp+0x30]
 3a2:	40 0f 92 c7          	setb   dil
 3a6:	b8 00 00 00 00       	mov    eax,0x0
 3ab:	48 0f 43 e8          	cmovae rbp,rax
 3af:	48 89 e8             	mov    rax,rbp
 3b2:	48 c1 e8 06          	shr    rax,0x6
 3b6:	4c 8b 4c 24 50       	mov    r9,QWORD PTR [rsp+0x50]
 3bb:	49 8b 04 c1          	mov    rax,QWORD PTR [r9+rax*8]
 3bf:	48 0f a3 e8          	bt     rax,rbp
 3c3:	0f 92 c0             	setb   al
 3c6:	40 20 f8             	and    al,dil
 3c9:	20 d0                	and    al,dl
 3cb:	48 8b 54 24 20       	mov    rdx,QWORD PTR [rsp+0x20]
 3d0:	0f b6 c0             	movzx  eax,al
 3d3:	48 d3 e0             	shl    rax,cl
 3d6:	49 09 c0             	or     r8,rax
 3d9:	48 83 c1 01          	add    rcx,0x1
 3dd:	48 83 c6 04          	add    rsi,0x4
 3e1:	48 83 f9 20          	cmp    rcx,0x20
 3e5:	75 89                	jne    0x370
 3e7:	4d 85 c0             	test   r8,r8
 3ea:	48 8b 5c 24 10       	mov    rbx,QWORD PTR [rsp+0x10]
 3ef:	4c 8b 4c 24 28       	mov    r9,QWORD PTR [rsp+0x28]
 3f4:	48 8b 6c 24 60       	mov    rbp,QWORD PTR [rsp+0x60]
 3f9:	bf 00 00 00 00       	mov    edi,0x0
 3fe:	75 2a                	jne    0x42a
 400:	e9 1b fe ff ff       	jmp    0x220
 405:	66 2e 0f 1f 84 00 00 	cs nop WORD PTR [rax+rax*1+0x0]
 40c:	00 00 00 
 40f:	90                   	nop
 410:	49 83 c4 01          	add    r12,0x1
 414:	4c 8b 84 24 a8 00 00 	mov    r8,QWORD PTR [rsp+0xa8]
 41b:	00 
 41c:	4d 85 c0             	test   r8,r8
 41f:	48 8b 54 24 20       	mov    rdx,QWORD PTR [rsp+0x20]
 424:	0f 84 f6 fd ff ff    	je     0x220
 42a:	4d 0f bc d8          	bsf    r11,r8
 42e:	49 8d 70 ff          	lea    rsi,[r8-0x1]
 432:	4c 21 c6             	and    rsi,r8
 435:	48 89 b4 24 a8 00 00 	mov    QWORD PTR [rsp+0xa8],rsi
 43c:	00 
 43d:	49 01 d3             	add    r11,rdx
 440:	48 8b 84 24 a0 00 00 	mov    rax,QWORD PTR [rsp+0xa0]
 447:	00 
 448:	42 8b 34 98          	mov    esi,DWORD PTR [rax+r11*4]
 44c:	4c 89 c8             	mov    rax,r9
 44f:	4c 29 f0             	sub    rax,r14
 452:	66 2e 0f 1f 84 00 00 	cs nop WORD PTR [rax+rax*1+0x0]
 459:	00 00 00 
 45c:	0f 1f 40 00          	nop    DWORD PTR [rax+0x0]
 460:	48 83 f8 08          	cmp    rax,0x8
 464:	72 4e                	jb     0x4b4
 466:	49 8d 56 08          	lea    rdx,[r14+0x8]
 46a:	48 83 c0 f8          	add    rax,0xfffffffffffffff8
 46e:	42 39 74 b3 1c       	cmp    DWORD PTR [rbx+r14*4+0x1c],esi
 473:	49 89 d6             	mov    r14,rdx
 476:	7c e8                	jl     0x460
 478:	31 c0                	xor    eax,eax
 47a:	41 89 f0             	mov    r8d,esi
 47d:	39 74 93 ec          	cmp    DWORD PTR [rbx+rdx*4-0x14],esi
 481:	0f 9c c0             	setl   al
 484:	48 8d 0c 82          	lea    rcx,[rdx+rax*4]
 488:	48 83 c1 f8          	add    rcx,0xfffffffffffffff8
 48c:	48 8d 3c 82          	lea    rdi,[rdx+rax*4]
 490:	39 74 bb e4          	cmp    DWORD PTR [rbx+rdi*4-0x1c],esi
 494:	bf 00 00 00 00       	mov    edi,0x0
 499:	4c 8b 4c 24 28       	mov    r9,QWORD PTR [rsp+0x28]
 49e:	48 8d 44 82 fa       	lea    rax,[rdx+rax*4-0x6]
 4a3:	48 0f 4d c1          	cmovge rax,rcx
 4a7:	45 31 f6             	xor    r14d,r14d
 4aa:	39 34 83             	cmp    DWORD PTR [rbx+rax*4],esi
 4ad:	41 0f 9c c6          	setl   r14b
 4b1:	49 01 c6             	add    r14,rax
 4b4:	4d 39 ce             	cmp    r14,r9
 4b7:	73 19                	jae    0x4d2
 4b9:	0f 1f 80 00 00 00 00 	nop    DWORD PTR [rax+0x0]
 4c0:	42 39 34 b3          	cmp    DWORD PTR [rbx+r14*4],esi
 4c4:	7d 0c                	jge    0x4d2
 4c6:	49 83 c6 01          	add    r14,0x1
 4ca:	4d 39 f1             	cmp    r9,r14
 4cd:	75 f1                	jne    0x4c0
 4cf:	4d 89 ce             	mov    r14,r9
 4d2:	48 8b 84 24 98 00 00 	mov    rax,QWORD PTR [rsp+0x98]
 4d9:	00 
 4da:	89 f1                	mov    ecx,esi
 4dc:	42 89 34 a0          	mov    DWORD PTR [rax+r12*4],esi
 4e0:	48 8b 84 24 88 00 00 	mov    rax,QWORD PTR [rsp+0x88]
 4e7:	00 
 4e8:	42 8b 04 98          	mov    eax,DWORD PTR [rax+r11*4]
 4ec:	4b 8d 14 24          	lea    rdx,[r12+r12*1]
 4f0:	4c 8b 84 24 90 00 00 	mov    r8,QWORD PTR [rsp+0x90]
 4f7:	00 
 4f8:	43 89 04 e0          	mov    DWORD PTR [r8+r12*8],eax
 4fc:	48 8b 84 24 80 00 00 	mov    rax,QWORD PTR [rsp+0x80]
 503:	00 
 504:	42 8b 04 98          	mov    eax,DWORD PTR [rax+r11*4]
 508:	43 89 44 e0 04       	mov    DWORD PTR [r8+r12*8+0x4],eax
 50d:	4c 89 e0             	mov    rax,r12
 510:	48 c1 e0 04          	shl    rax,0x4
 514:	f3 41 0f 7f 64 05 00 	movdqu XMMWORD PTR [r13+rax*1+0x0],xmm4
 51b:	43 c7 04 a2 00 00 00 	mov    DWORD PTR [r10+r12*4],0x0
 522:	00 
 523:	66 0f 6e c6          	movd   xmm0,esi
 527:	66 0f 70 c0 00       	pshufd xmm0,xmm0,0x0
 52c:	eb 29                	jmp    0x557
 52e:	66 90                	xchg   ax,ax
 530:	49 83 fb ff          	cmp    r11,0xffffffffffffffff
 534:	0f 84 26 03 00 00    	je     0x860
 53a:	4c 89 d8             	mov    rax,r11
 53d:	48 f7 d0             	not    rax
 540:	48 0f bc c0          	bsf    rax,rax
 544:	49 01 c6             	add    r14,rax
 547:	49 81 fb ff 00 00 00 	cmp    r11,0xff
 54e:	4c 89 c3             	mov    rbx,r8
 551:	0f 85 b9 fe ff ff    	jne    0x410
 557:	4c 89 c8             	mov    rax,r9
 55a:	4c 29 f0             	sub    rax,r14
 55d:	0f 86 ad fe ff ff    	jbe    0x410
 563:	48 83 f8 08          	cmp    rax,0x8
 567:	72 67                	jb     0x5d0
 569:	f3 42 0f 6f 0c b3    	movdqu xmm1,XMMWORD PTR [rbx+r14*4]
 56f:	49 89 d8             	mov    r8,rbx
 572:	f3 42 0f 6f 54 b3 10 	movdqu xmm2,XMMWORD PTR [rbx+r14*4+0x10]
 579:	66 0f 76 d0          	pcmpeqd xmm2,xmm0
 57d:	66 0f 76 c8          	pcmpeqd xmm1,xmm0
 581:	66 0f 6b ca          	packssdw xmm1,xmm2
 585:	66 0f 63 c9          	packsswb xmm1,xmm1
 589:	66 0f d7 c1          	pmovmskb eax,xmm1
 58d:	44 0f b6 d8          	movzx  r11d,al
 591:	48 8b 44 24 68       	mov    rax,QWORD PTR [rsp+0x68]
 596:	f3 42 0f 6f 0c b0    	movdqu xmm1,XMMWORD PTR [rax+r14*4]
 59c:	f3 42 0f 6f 54 b0 10 	movdqu xmm2,XMMWORD PTR [rax+r14*4+0x10]
 5a3:	66 0f 66 d5          	pcmpgtd xmm2,xmm5
 5a7:	66 0f 66 cd          	pcmpgtd xmm1,xmm5
 5ab:	66 0f 6b ca          	packssdw xmm1,xmm2
 5af:	66 0f 63 c9          	packsswb xmm1,xmm1
 5b3:	66 0f d7 c1          	pmovmskb eax,xmm1
 5b7:	0f b6 c8             	movzx  ecx,al
 5ba:	4c 21 d9             	and    rcx,r11
 5bd:	0f 85 84 02 00 00    	jne    0x847
 5c3:	e9 68 ff ff ff       	jmp    0x530
 5c8:	0f 1f 84 00 00 00 00 	nop    DWORD PTR [rax+rax*1+0x0]
 5cf:	00 
 5d0:	31 c0                	xor    eax,eax
 5d2:	42 39 34 b3          	cmp    DWORD PTR [rbx+r14*4],esi
 5d6:	0f 94 c0             	sete   al
 5d9:	49 8d 4e 01          	lea    rcx,[r14+0x1]
 5dd:	4c 39 c9             	cmp    rcx,r9
 5e0:	41 0f 92 c0          	setb   r8b
 5e4:	4a 8d 0c b5 04 00 00 	lea    rcx,[r14*4+0x4]
 5eb:	00 
 5ec:	48 0f 43 cf          	cmovae rcx,rdi
 5f0:	48 89 4c 24 38       	mov    QWORD PTR [rsp+0x38],rcx
 5f5:	39 34 0b             	cmp    DWORD PTR [rbx+rcx*1],esi
 5f8:	0f 94 c1             	sete   cl
 5fb:	44 20 c1             	and    cl,r8b
 5fe:	0f b6 c9             	movzx  ecx,cl
 601:	48 8d 2c 48          	lea    rbp,[rax+rcx*2]
 605:	49 8d 4e 02          	lea    rcx,[r14+0x2]
 609:	4c 39 c9             	cmp    rcx,r9
 60c:	0f 92 c1             	setb   cl
 60f:	4a 8d 04 b5 08 00 00 	lea    rax,[r14*4+0x8]
 616:	00 
 617:	48 0f 43 c7          	cmovae rax,rdi
 61b:	48 89 44 24 30       	mov    QWORD PTR [rsp+0x30],rax
 620:	39 34 03             	cmp    DWORD PTR [rbx+rax*1],esi
 623:	0f 94 c0             	sete   al
 626:	20 c8                	and    al,cl
 628:	0f b6 c0             	movzx  eax,al
 62b:	48 8d 04 85 00 00 00 	lea    rax,[rax*4+0x0]
 632:	00 
 633:	48 01 e8             	add    rax,rbp
 636:	48 89 84 24 b8 00 00 	mov    QWORD PTR [rsp+0xb8],rax
 63d:	00 
 63e:	49 8d 4e 03          	lea    rcx,[r14+0x3]
 642:	4c 39 c9             	cmp    rcx,r9
 645:	0f 92 c1             	setb   cl
 648:	4a 8d 04 b5 0c 00 00 	lea    rax,[r14*4+0xc]
 64f:	00 
 650:	48 0f 43 c7          	cmovae rax,rdi
 654:	48 89 84 24 c8 00 00 	mov    QWORD PTR [rsp+0xc8],rax
 65b:	00 
 65c:	39 34 03             	cmp    DWORD PTR [rbx+rax*1],esi
 65f:	0f 94 c0             	sete   al
 662:	20 c8                	and    al,cl
 664:	0f b6 e8             	movzx  ebp,al
 667:	49 8d 46 04          	lea    rax,[r14+0x4]
 66b:	4c 39 c8             	cmp    rax,r9
 66e:	4e 8d 14 b5 10 00 00 	lea    r10,[r14*4+0x10]
 675:	00 
 676:	4c 0f 43 d7          	cmovae r10,rdi
 67a:	0f 92 c0             	setb   al
 67d:	42 39 34 13          	cmp    DWORD PTR [rbx+r10*1],esi
 681:	0f 94 c1             	sete   cl
 684:	20 c1                	and    cl,al
 686:	0f b6 c1             	movzx  eax,cl
 689:	48 c1 e0 04          	shl    rax,0x4
 68d:	49 8d 4e 05          	lea    rcx,[r14+0x5]
 691:	4c 39 c9             	cmp    rcx,r9
 694:	4a 8d 0c b5 14 00 00 	lea    rcx,[r14*4+0x14]
 69b:	00 
 69c:	48 0f 43 cf          	cmovae rcx,rdi
 6a0:	48 89 8c 24 c0 00 00 	mov    QWORD PTR [rsp+0xc0],rcx
 6a7:	00 
 6a8:	41 0f 92 c0          	setb   r8b
 6ac:	39 34 0b             	cmp    DWORD PTR [rbx+rcx*1],esi
 6af:	0f 94 c1             	sete   cl
 6b2:	44 20 c1             	and    cl,r8b
 6b5:	0f b6 c9             	movzx  ecx,cl
 6b8:	48 c1 e1 05          	shl    rcx,0x5
 6bc:	48 09 c1             	or     rcx,rax
 6bf:	49 8d 46 06          	lea    rax,[r14+0x6]
 6c3:	4c 39 c8             	cmp    rax,r9
 6c6:	0f 92 c0             	setb   al
 6c9:	4e 8d 04 b5 18 00 00 	lea    r8,[r14*4+0x18]
 6d0:	00 
 6d1:	4c 0f 43 c7          	cmovae r8,rdi
 6d5:	42 39 34 03          	cmp    DWORD PTR [rbx+r8*1],esi
 6d9:	41 bb 00 00 00 00    	mov    r11d,0x0
 6df:	48 8b bc 24 b8 00 00 	mov    rdi,QWORD PTR [rsp+0xb8]
 6e6:	00 
 6e7:	48 8d 3c ef          	lea    rdi,[rdi+rbp*8]
 6eb:	40 0f 94 c5          	sete   bpl
 6ef:	40 20 c5             	and    bpl,al
 6f2:	40 0f b6 ed          	movzx  ebp,bpl
 6f6:	48 c1 e5 06          	shl    rbp,0x6
 6fa:	48 09 cd             	or     rbp,rcx
 6fd:	48 09 fd             	or     rbp,rdi
 700:	49 8d 46 07          	lea    rax,[r14+0x7]
 704:	4c 39 c8             	cmp    rax,r9
 707:	4a 8d 3c b5 1c 00 00 	lea    rdi,[r14*4+0x1c]
 70e:	00 
 70f:	49 0f 43 fb          	cmovae rdi,r11
 713:	0f 92 c1             	setb   cl
 716:	39 34 3b             	cmp    DWORD PTR [rbx+rdi*1],esi
 719:	0f 94 c0             	sete   al
 71c:	20 c8                	and    al,cl
 71e:	44 0f b6 d8          	movzx  r11d,al
 722:	49 c1 e3 07          	shl    r11,0x7
 726:	49 09 eb             	or     r11,rbp
 729:	31 c0                	xor    eax,eax
 72b:	4c 8b 4c 24 68       	mov    r9,QWORD PTR [rsp+0x68]
 730:	43 81 3c b1 f4 23 00 	cmp    DWORD PTR [r9+r14*4],0x23f4
 737:	00 
 738:	0f 9d c0             	setge  al
 73b:	31 c9                	xor    ecx,ecx
 73d:	48 8b 5c 24 38       	mov    rbx,QWORD PTR [rsp+0x38]
 742:	41 81 3c 19 f4 23 00 	cmp    DWORD PTR [r9+rbx*1],0x23f4
 749:	00 
 74a:	0f 9d c1             	setge  cl
 74d:	48 8d 04 48          	lea    rax,[rax+rcx*2]
 751:	31 c9                	xor    ecx,ecx
 753:	48 8b 5c 24 30       	mov    rbx,QWORD PTR [rsp+0x30]
 758:	41 81 3c 19 f4 23 00 	cmp    DWORD PTR [r9+rbx*1],0x23f4
 75f:	00 
 760:	0f 9d c1             	setge  cl
 763:	31 ed                	xor    ebp,ebp
 765:	48 8b 9c 24 c8 00 00 	mov    rbx,QWORD PTR [rsp+0xc8]
 76c:	00 
 76d:	41 81 3c 19 f4 23 00 	cmp    DWORD PTR [r9+rbx*1],0x23f4
 774:	00 
 775:	48 8d 04 88          	lea    rax,[rax+rcx*4]
 779:	40 0f 9d c5          	setge  bpl
 77d:	48 8d 04 e8          	lea    rax,[rax+rbp*8]
 781:	45 31 ff             	xor    r15d,r15d
 784:	43 81 3c 11 f4 23 00 	cmp    DWORD PTR [r9+r10*1],0x23f4
 78b:	00 
 78c:	4c 8b 54 24 58       	mov    r10,QWORD PTR [rsp+0x58]
 791:	41 0f 9d c7          	setge  r15b
 795:	49 c1 e7 04          	shl    r15,0x4
 799:	49 09 c7             	or     r15,rax
 79c:	31 c0                	xor    eax,eax
 79e:	48 8b 8c 24 c0 00 00 	mov    rcx,QWORD PTR [rsp+0xc0]
 7a5:	00 
 7a6:	41 81 3c 09 f4 23 00 	cmp    DWORD PTR [r9+rcx*1],0x23f4
 7ad:	00 
 7ae:	0f 9d c0             	setge  al
 7b1:	48 c1 e0 05          	shl    rax,0x5
 7b5:	31 db                	xor    ebx,ebx
 7b7:	43 81 3c 01 f4 23 00 	cmp    DWORD PTR [r9+r8*1],0x23f4
 7be:	00 
 7bf:	0f 9d c3             	setge  bl
 7c2:	48 c1 e3 06          	shl    rbx,0x6
 7c6:	48 09 c3             	or     rbx,rax
 7c9:	31 c9                	xor    ecx,ecx
 7cb:	41 81 3c 39 f4 23 00 	cmp    DWORD PTR [r9+rdi*1],0x23f4
 7d2:	00 
 7d3:	bf 00 00 00 00       	mov    edi,0x0
 7d8:	48 8b 6c 24 60       	mov    rbp,QWORD PTR [rsp+0x60]
 7dd:	4c 8b 4c 24 28       	mov    r9,QWORD PTR [rsp+0x28]
 7e2:	0f 9d c1             	setge  cl
 7e5:	48 c1 e1 07          	shl    rcx,0x7
 7e9:	48 09 d9             	or     rcx,rbx
 7ec:	4c 8b 44 24 10       	mov    r8,QWORD PTR [rsp+0x10]
 7f1:	4c 09 f9             	or     rcx,r15
 7f4:	4c 8b bc 24 b0 00 00 	mov    r15,QWORD PTR [rsp+0xb0]
 7fb:	00 
 7fc:	4c 21 d9             	and    rcx,r11
 7ff:	75 46                	jne    0x847
 801:	e9 2a fd ff ff       	jmp    0x530
 806:	66 2e 0f 1f 84 00 00 	cs nop WORD PTR [rax+rax*1+0x0]
 80d:	00 00 00 
 810:	48 0f bc c1          	bsf    rax,rcx
 814:	4c 01 f0             	add    rax,r14
 817:	66 0f 28 cb          	movapd xmm1,xmm3
 81b:	f2 41 0f 5c 0c c7    	subsd  xmm1,QWORD PTR [r15+rax*8]
 821:	f2 0f 59 4c c5 00    	mulsd  xmm1,QWORD PTR [rbp+rax*8+0x0]
 827:	48 8d 41 ff          	lea    rax,[rcx-0x1]
 82b:	f2 41 0f 58 4c d5 00 	addsd  xmm1,QWORD PTR [r13+rdx*8+0x0]
 832:	f2 41 0f 11 4c d5 00 	movsd  QWORD PTR [r13+rdx*8+0x0],xmm1
 839:	43 83 04 a2 01       	add    DWORD PTR [r10+r12*4],0x1
 83e:	48 21 c1             	and    rcx,rax
 841:	0f 84 e9 fc ff ff    	je     0x530
 847:	48 85 c9             	test   rcx,rcx
 84a:	75 c4                	jne    0x810
 84c:	b8 40 00 00 00       	mov    eax,0x40
 851:	eb c1                	jmp    0x814
 853:	66 2e 0f 1f 84 00 00 	cs nop WORD PTR [rax+rax*1+0x0]
 85a:	00 00 00 
 85d:	0f 1f 00             	nop    DWORD PTR [rax]
 860:	b8 40 00 00 00       	mov    eax,0x40
 865:	e9 da fc ff ff       	jmp    0x544
	...
