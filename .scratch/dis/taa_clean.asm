cs_5_0
dcl_globalFlags refactoringAllowed
dcl_constantbuffer CB0[25], immediateIndexed
dcl_sampler s0, mode_default
dcl_sampler s1, mode_default
dcl_resource_texture2d (float,float,float,float) t0
dcl_resource_texture2d (float,float,float,float) t1
dcl_resource_texture2d (float,float,float,float) t2
dcl_resource_texture2d (float,float,float,float) t3
dcl_resource_texture2d (float,float,float,float) t4
dcl_uav_typed_texture2d (float,float,float,float) u0
dcl_uav_typed_texture2d (float,float,float,float) u2
dcl_uav_typed_texture2d (float,float,float,float) u3
dcl_input vThreadIDInGroupFlattened
dcl_input vThreadGroupID.xy
dcl_input vThreadID.xy
dcl_temps 13
dcl_tgsm_structured g0, 120, 10
dcl_thread_group 8, 8, 1
itof r0.xy, vThreadID.xyxx
add r0.xy, r0.xyxx, l(0.500000, 0.500000, 0.000000, 0.000000)
mul r0.zw, r0.xxxy, cb0[0].zzzw
mov r1.xy, vThreadID.xyxx
mov r1.zw, l(0,0,0,0)
ld_indexable(texture2d)(float,float,float,float) r2.z, r1.xyww, t0.yzxw
mad r0.zw, r0.zzzw, l(0.000000, 0.000000, 2.000000, 2.000000), l(0.000000, 0.000000, -1.000000, -1.000000)
iadd r3.xyzw, r1.xyww, l(1, 1, 0, 0)
ld_indexable(texture2d)(float,float,float,float) r4.xy, r3.xyww, t1.xyzw
iadd r5.xyzw, r1.xyww, l(1, -1, 0, 0)
ld_indexable(texture2d)(float,float,float,float) r6.xy, r5.xyww, t1.xyzw
iadd r7.xyzw, r1.xyww, l(-1, 1, 0, 0)
ld_indexable(texture2d)(float,float,float,float) r8.xy, r7.xyww, t1.xyzw
iadd r9.xyzw, r1.xyww, l(-1, -1, 0, 0)
ld_indexable(texture2d)(float,float,float,float) r10.xy, r9.xyww, t1.xyzw
min r11.xy, r4.xyxx, r6.xyxx
min r11.zw, r8.xxxy, r10.xxxy
min r11.xy, r11.zwzz, r11.xyxx
max r11.zw, r4.xxxy, r6.xxxy
max r12.xy, r8.xyxx, r10.xyxx
max r11.zw, r11.zzzw, r12.xxxy
add r12.xy, -r11.xyxx, r11.zwzz
dp2 r4.w, l(1.000000, 1.000000, 0.000000, 0.000000), r12.xyxx
add r12.xy, |r11.zwzz|, |r11.xyxx|
dp2 r6.w, l(0.125000, 0.125000, 0.000000, 0.000000), r12.xyxx
add r6.w, r6.w, l(0.000100)
lt r4.w, r4.w, r6.w
if_nz r4.w
  add r11.xy, r11.zwzz, r11.xyxx
  mul r11.xy, r11.xyxx, l(0.250000, -0.250000, 0.000000, 0.000000)
else 
  ld_indexable(texture2d)(float,float,float,float) r12.xy, r1.xyww, t1.xyzw
  ld_indexable(texture2d)(float,float,float,float) r12.z, r1.xyzw, t0.yzxw
  ld_indexable(texture2d)(float,float,float,float) r4.z, r3.xyzw, t0.yzxw
  ld_indexable(texture2d)(float,float,float,float) r6.z, r5.xyzw, t0.yzxw
  ld_indexable(texture2d)(float,float,float,float) r8.z, r7.xyzw, t0.yzxw
  ld_indexable(texture2d)(float,float,float,float) r10.z, r9.xyzw, t0.yzxw
  lt r1.x, r6.z, r4.z
  movc r1.xyz, r1.xxxx, r4.xyzx, r6.xyzx
  lt r1.w, r10.z, r8.z
  movc r3.xyz, r1.wwww, r8.xyzx, r10.xyzx
  lt r1.w, r12.z, r1.z
  movc r1.xyz, r1.wwww, r1.xyzx, r12.xyzx
  lt r1.z, r1.z, r3.z
  movc r1.xy, r1.zzzz, r3.xyxx, r1.xyxx
  mul r11.xy, r1.xyxx, l(0.500000, -0.500000, 0.000000, 0.000000)
endif 
mad r0.xy, r0.xyxx, cb0[0].zwzz, -r11.xyxx
utof r1.xy, cb0[0].xyxx
mul r1.zw, r1.xxxy, -r11.xxxy
mov_sat r3.xy, r0.xyxx
ne r3.zw, r0.xxxy, r3.xxxy
or r3.z, r3.w, r3.z
mul r4.xy, cb0[22].zwzz, l(30.000000, 30.000000, 0.000000, 0.000000)
div r5.xyzw, -r11.xyxx, r4.xxxx
dp2 r3.w, r5.ywyy, r5.ywyy
sqrt r3.w, r3.w
min r3.w, r3.w, l(1.000000)
mul r2.xy, r0.zwzz, l(1.000000, -1.000000, 0.000000, 0.000000)
mov r2.w, l(1.000000)
dp4 r6.x, r2.xyzw, cb0[7].xyzw
dp4 r6.y, r2.xyzw, cb0[8].xyzw
dp4 r6.z, r2.xyzw, cb0[10].xyzw
div r2.xyw, r6.xyxz, r6.zzzz
div r6.x, r2.x, r2.w
div r6.y, -r2.y, r2.w
mad r0.zw, r6.xxxy, l(0.000000, 0.000000, 0.500000, 0.500000), l(0.000000, 0.000000, 0.500000, 0.500000)
add r0.xy, -r0.xyxx, r0.zwzz
dp2 r0.x, r0.xyxx, r0.xyxx
sqrt r0.x, r0.x
div_sat r0.x, r0.x, r4.y
mul r0.y, r0.x, r3.w
lt r0.y, l(0.000977), r0.y
div r0.x, r3.w, r0.x
sqrt r0.x, r0.x
movc r0.x, r0.y, r0.x, l(1.000000)
sample_l_indexable(texture2d)(float,float,float,float) r0.yz, r3.xyxx, t2.zxyw, s1, l(0.000000)
mad r0.yz, r0.yyzy, l(0.000000, 2.000000, 2.000000, 0.000000), l(0.000000, -1.000000, -1.000000, 0.000000)
mul r0.yz, r0.yyzy, cb0[23].zzzz
mul r0.yz, |r0.yyzy|, r0.yyzy
mul r2.xy, r0.xxxx, r0.yzyy
dp2 r0.w, r2.xyxx, r2.xyxx
sqrt r0.w, r0.w
min r0.w, r0.w, l(1.000000)
mad r0.xy, -r0.yzyy, r0.xxxx, r5.wyww
dp2 r0.x, |r0.xyxx|, l(1.000000, 1.000000, 0.000000, 0.000000)
mul_sat r0.x, r0.x, cb0[24].y
udiv r2.x, r4.x, vThreadIDInGroupFlattened.x, l(10)
mov r4.y, r2.x
iadd r0.yz, r4.xxyx, l(0, -1, -1, 0)
ishl r4.xy, vThreadGroupID.xyxx, l(3, 3, 0, 0)
iadd r6.xy, r0.yzyy, r4.xyxx
mov r6.zw, l(0,0,0,0)
ld_indexable(texture2d)(float,float,float,float) r6.xyz, r6.xyzw, t3.xyzw
max r6.xyz, r6.xyzx, l(0.000000, 0.000000, 0.000000, 0.000000)
f32tof16 r6.xyz, r6.xyzx
utof r6.xyz, r6.xyzx
mul r6.xyz, r6.xyzx, cb0[2].yyyy
dp3 r7.x, r6.xyzx, l(0.212600, 0.715200, 0.072200, 0.000000)
dp3 r7.y, r6.xyzx, l(-0.114572, -0.385428, 0.500000, 0.000000)
dp3 r7.z, r6.xyzx, l(0.500000, -0.454153, -0.045847, 0.000000)
imad r0.y, r0.y, l(12), l(12)
store_structured g0.xyz, r2.x, r0.y, r7.xyzx
iadd r0.y, vThreadIDInGroupFlattened.x, l(64)
mov r4.z, l(-1)
mov r6.zw, l(0,0,0,0)
mov r0.z, r0.y
loop 
  uge r2.x, r0.z, l(100)
  breakc_nz r2.x
  udiv r2.x, r7.x, r0.z, l(10)
  mov r7.y, r2.x
  iadd r2.yw, r4.zzzy, r7.xxxy
  iadd r6.xy, r4.xzxx, r2.ywyy
  ld_indexable(texture2d)(float,float,float,float) r7.xyz, r6.xyzw, t3.xyzw
  max r7.xyz, r7.xyzx, l(0.000000, 0.000000, 0.000000, 0.000000)
  f32tof16 r7.xyz, r7.xyzx
  utof r7.xyz, r7.xyzx
  mul r7.xyz, r7.xyzx, cb0[2].yyyy
  dp3 r8.x, r7.xyzx, l(0.212600, 0.715200, 0.072200, 0.000000)
  dp3 r8.y, r7.xyzx, l(-0.114572, -0.385428, 0.500000, 0.000000)
  dp3 r8.z, r7.xyzx, l(0.500000, -0.454153, -0.045847, 0.000000)
  imad r2.y, r2.y, l(12), l(12)
  store_structured g0.xyz, r2.x, r2.y, r8.xyzx
  iadd r0.z, r0.z, l(64)
endloop 
and r0.yz, vThreadID.xxyx, l(0, 7, 7, 0)
sync_g_t
iadd r2.xy, r0.zzzz, l(1, 2, 0, 0)
imul null, r2.w, r0.y, l(12)
imad r4.xy, r0.yyyy, l(12, 12, 0, 0), l(12, 24, 0, 0)
ld_structured r6.xyz, r2.x, r4.x, g0.xyzx
mad r4.zw, r3.xxxy, r1.xxxy, l(0.000000, 0.000000, -0.500000, -0.500000)
round_ni r4.zw, r4.zzzw
add r7.xyzw, r4.zwzw, l(0.500000, 0.500000, -0.500000, -0.500000)
mad r1.xy, r3.xyxx, r1.xyxx, -r7.xyxx
mul r3.xy, r1.xyxx, r1.xyxx
mul r8.xy, r1.xyxx, r3.xyxx
mad r8.zw, r3.xxxy, r1.xxxy, r1.xxxy
mad r8.zw, -r8.zzzw, l(0.000000, 0.000000, 0.500000, 0.500000), r3.xxxy
mul r9.xy, r3.xyxx, l(2.500000, 2.500000, 0.000000, 0.000000)
mad r8.xy, r8.xyxx, l(1.500000, 1.500000, 0.000000, 0.000000), -r9.xyxx
add r8.xy, r8.xyxx, l(1.000000, 1.000000, 0.000000, 0.000000)
mad r1.xy, r3.xyxx, r1.xyxx, -r3.xyxx
mul r3.xy, r1.xyxx, l(0.500000, 0.500000, 0.000000, 0.000000)
add r9.xy, -r8.zwzz, l(1.000000, 1.000000, 0.000000, 0.000000)
add r9.xy, -r8.xyxx, r9.xyxx
mad r1.xy, -r1.xyxx, l(0.500000, 0.500000, 0.000000, 0.000000), r9.xyxx
add r8.xy, r1.xyxx, r8.xyxx
mul r9.xw, r7.zzzw, cb0[0].zzzw
div r1.xy, r1.xyxx, r8.xyxx
add r1.xy, r1.xyxx, r7.xyxx
mul r9.yz, r1.yyxy, cb0[0].wwzw
add r1.xy, r4.zwzz, l(2.500000, 2.500000, 0.000000, 0.000000)
mul r7.xy, r1.xyxx, cb0[0].zwzz
sample_l_indexable(texture2d)(float,float,float,float) r10.xyz, r9.xwxx, t4.xyzw, s0, l(0.000000)
mul r10.xyz, r8.zzzz, r10.xyzx
sample_l_indexable(texture2d)(float,float,float,float) r11.xyz, r9.zwzz, t4.xyzw, s1, l(0.000000)
mul r11.xyz, r8.xxxx, r11.xyzx
mul r11.xyz, r8.wwww, r11.xyzx
mad r10.xyz, r10.xyzx, r8.wwww, r11.xyzx
mov r7.zw, r9.wwwy
sample_l_indexable(texture2d)(float,float,float,float) r11.xyz, r7.xzxx, t4.xyzw, s0, l(0.000000)
mul r11.xyz, r3.xxxx, r11.xyzx
mad r10.xyz, r11.xyzx, r8.wwww, r10.xyzx
sample_l_indexable(texture2d)(float,float,float,float) r11.xyz, r9.xyxx, t4.xyzw, s1, l(0.000000)
mul r11.xyz, r8.zzzz, r11.xyzx
mad r10.xyz, r11.xyzx, r8.yyyy, r10.xyzx
sample_l_indexable(texture2d)(float,float,float,float) r11.xyz, r9.zyzz, t4.xyzw, s1, l(0.000000)
mul r11.xyz, r8.xxxx, r11.xyzx
mad r10.xyz, r11.xyzx, r8.yyyy, r10.xyzx
sample_l_indexable(texture2d)(float,float,float,float) r11.xyz, r7.xwxx, t4.xyzw, s1, l(0.000000)
mul r11.xyz, r3.xxxx, r11.xyzx
mad r10.xyz, r11.xyzx, r8.yyyy, r10.xyzx
mov r9.y, r7.y
sample_l_indexable(texture2d)(float,float,float,float) r11.xyz, r9.xyxx, t4.xyzw, s0, l(0.000000)
mul r8.yzw, r8.zzzz, r11.xxyz
mad r8.yzw, r8.yyzw, r3.yyyy, r10.xxyz
sample_l_indexable(texture2d)(float,float,float,float) r9.xyz, r9.zyzz, t4.xyzw, s1, l(0.000000)
mul r9.xyz, r8.xxxx, r9.xyzx
mad r8.xyz, r9.xyzx, r3.yyyy, r8.yzwy
sample_l_indexable(texture2d)(float,float,float,float) r7.xyz, r7.xyxx, t4.xyzw, s0, l(0.000000)
mul r7.xyz, r3.xxxx, r7.xyzx
mad r7.xyz, r7.xyzx, r3.yyyy, r8.xyzx
mul r7.xyz, r7.xyzx, cb0[24].xxxx
max r7.xyz, r7.xyzx, l(0.000000, 0.000000, 0.000000, 0.000000)
f32tof16 r7.xyz, r7.xyzx
utof r7.xyz, r7.xyzx
mul r7.xyz, r7.xyzx, cb0[2].yyyy
dp3 r8.x, r7.xyzx, l(0.212600, 0.715200, 0.072200, 0.000000)
dp3 r8.y, r7.xyzx, l(-0.114572, -0.385428, 0.500000, 0.000000)
dp3 r8.z, r7.xyzx, l(0.500000, -0.454153, -0.045847, 0.000000)
ld_structured r7.xyz, r0.z, r4.x, g0.xyzx
ld_structured r9.xyz, r2.x, r2.w, g0.xyzx
min r10.xyz, r7.xyzx, r9.xyzx
ld_structured r4.yzw, r2.x, r4.y, g0.xxyz
ld_structured r2.xyw, r2.y, r4.x, g0.xyxz
min r11.xyz, r2.xywx, r4.yzwy
min r10.xyz, r10.xyzx, r11.xyzx
min r10.xyz, r6.xyzx, r10.xyzx
max r7.xyz, r7.xyzx, r9.xyzx
max r2.xyw, r2.xyxw, r4.yzyw
max r2.xyw, r2.xyxw, r7.xyxz
max r2.xyw, r6.xyxz, r2.xyxw
max r4.xyz, r8.xyzx, r10.xyzx
min r4.xyz, r2.xywx, r4.xyzx
add r7.xyz, -r6.xyzx, r4.xyzx
dp3 r0.y, |r7.xyzx|, l(1.000000, 1.000000, 1.000000, 0.000000)
add r7.xyz, -r6.xyzx, r8.xyzx
dp3 r0.z, |r7.xyzx|, l(1.000000, 1.000000, 1.000000, 0.000000)
ge r0.y, r0.z, r0.y
movc r4.xyz, r0.yyyy, r4.xyzx, r8.xyzx
frc r0.yz, r1.zzwz
add r0.yz, -r0.yyzy, l(0.000000, 0.500000, 0.500000, 0.000000)
add r0.yz, -|r0.yyzy|, l(0.000000, 0.500000, 0.500000, 0.000000)
dp2 r0.y, l(1.000000, 1.000000, 0.000000, 0.000000), r0.yzyy
mul_sat r0.y, r0.y, cb0[1].z
add r0.z, -r8.x, r10.x
add r1.x, -r8.x, r2.x
min r0.z, |r0.z|, |r1.x|
div r1.x, l(1.000000, 1.000000, 1.000000, 1.000000), cb0[22].x
mul_sat r0.z, r0.z, r1.x
mad r1.x, r0.z, l(-2.000000), l(3.000000)
mul r0.xz, r0.xxzx, r0.xxzx
mul r0.z, r0.z, r1.x
mul r0.z, r0.z, l(0.125000)
max r0.x, r0.x, r0.z
mul r0.y, r0.y, l(0.200000)
max r0.x, r0.y, r0.x
mul r0.y, r2.z, cb0[1].w
max r0.z, r0.w, r3.w
mul r0.z, r0.z, l(16.000000)
mul_sat r0.z, r0.z, cb0[1].z
mul_sat r0.y, r0.y, r0.z
max r0.x, r0.y, r0.x
add r0.yzw, -r4.xxyz, r6.xxyz
mul r0.yzw, |r0.yyzw|, l(0.000000, 512.000000, 512.000000, 512.000000)
div_sat r0.yzw, cb0[23].xxxx, r0.yyzw
max r0.xyz, r0.yzwy, r0.xxxx
add_sat r0.xyz, r0.xyzx, cb0[23].wwww
if_nz r3.z
  mov r4.xyz, r6.xyzx
endif 
add r1.xyz, -r4.xyzx, r6.xyzx
mad r0.xyz, r0.xyzx, r1.xyzx, r4.xyzx
max r1.xyz, r0.xyzx, l(-64520.000000, -64520.000000, -64520.000000, 0.000000)
min r1.xyz, r1.xyzx, l(64520.000000, 64520.000000, 64520.000000, 0.000000)
dp2 r0.w, r0.xzxx, l(1.000000, 1.574800, 0.000000, 0.000000)
dp3 r1.w, r0.xyzx, l(1.000000, -0.187324, -0.468124, 0.000000)
dp3 r0.x, r0.xyzx, l(1.000000, 1.855600, -0.000000, 0.000000)
mul r0.xy, r0.xwxx, cb0[2].wwww
max r0.xy, r0.xyxx, l(0.000000, 0.000000, 0.000000, 0.000000)
min r0.y, r0.y, cb0[2].w
ftou r0.y, r0.y
f16tof32 r2.xw, r0.yyyy
mul r0.y, r1.w, cb0[2].w
max r0.y, r0.y, l(0.000000)
min r0.xy, r0.xyxx, cb0[2].wwww
ftou r0.xy, r0.xyxx
f16tof32 r2.yz, r0.yyxy
max r0.xyzw, r2.xyzw, l(-64520.000000, -64520.000000, -64520.000000, -64520.000000)
min r0.xyzw, r0.xyzw, l(64520.000000, 64520.000000, 64520.000000, 64520.000000)
dp2 r1.w, r1.xzxx, l(1.000000, 1.574800, 0.000000, 0.000000)
dp3 r2.x, r1.xyzx, l(1.000000, -0.187324, -0.468124, 0.000000)
dp3 r1.x, r1.xyzx, l(1.000000, 1.855600, -0.000000, 0.000000)
mul r1.xy, r1.xwxx, cb0[2].wwww
max r1.xy, r1.xyxx, l(0.000000, 0.000000, 0.000000, 0.000000)
min r1.y, r1.y, cb0[2].w
ftou r1.y, r1.y
f16tof32 r3.xw, r1.yyyy
mul r1.y, r2.x, cb0[2].w
max r1.y, r1.y, l(0.000000)
min r1.xy, r1.xyxx, cb0[2].wwww
ftou r1.xy, r1.xyxx
f16tof32 r3.yz, r1.yyxy
store_uav_typed u3.xyzw, vThreadID.xyyy, r0.xyzw
store_uav_typed u2.xyzw, vThreadID.xyyy, r3.xyzw
sqrt r0.xyzw, |r5.wyww|
lt r1.xyzw, l(0.000000, 0.000000, 0.000000, 0.000000), r5.wyww
lt r2.xyzw, r5.xyzw, l(0.000000, 0.000000, 0.000000, 0.000000)
iadd r1.xyzw, -r1.xyzw, r2.xyzw
itof r1.xyzw, r1.xyzw
mul r0.xyzw, r0.xyzw, r1.xyzw
mad r0.xyzw, r0.xyzw, l(0.500000, 0.500000, 0.500000, 0.500000), l(0.500000, 0.500000, 0.500000, 0.500000)
store_uav_typed u0.xyzw, vThreadID.xyyy, r0.xyzw
ret 
// Approximately 0 instruction slots used
