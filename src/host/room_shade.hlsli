// The full-resolution arena floor in the final picture (resident_display.hlsl). Walls, doors, score panels and everything that
// stands on the floor stay in the arcade's own pixels. The including file declares roomBase, roomFinish,
// roomLight, roomArt, roomLamps, roomLinear(), the Room constants and linearSampler.
// colour linear; slope of the relief per page pixel; finish x gloss, y lamp; light linear; toward the page direction the
// strongest light comes from, longer the more sharply it falls off.
float3 roomShade(float3 colour,float2 slope,float2 finish,float3 light,float2 toward){
 float3 n=normalize(float3(-slope*1.35,1));
 static const float3 key=float3(-.4587,-.6182,.6382);          // the ceiling rig, up and to the left
 float relief=1+(dot(n,key)-key.z)*.95+dot(n.xy,toward)*1.15;  // a lamp or a blast beside it rakes across every edge
 float power=max(light.r,max(light.g,light.b));
 light*=lerp(.78,1.10,smoothstep(.10,1.25,power));              // hard light: what the lamps miss falls away
 float shine=pow(saturate(dot(n,normalize(key+float3(0,0,1)))),22)*.020;
 shine+=pow(saturate(dot(n,normalize(float3(toward*.9,1.25)))),30)*saturate(length(toward))*.085*saturate(power*.5);
 return colour*light*max(relief,.12)+shine*finish.x*light+colour*finish.y*1.15;
}
float3 roomLit(float2 uv){float4 l=roomLight.SampleLevel(linearSampler,uv,0);return l.a>.004?l.rgb/l.a:1;}
// Whether the page pixel at a position is arena floor: of this room, or of the one the camera is leaving.
bool roomFloorAt(float2 at){
 at=floor(at)+.5;                                              // whole pixels, so that a wall ends on one
 bool then=roomThen.z>0 && all(at>=roomThen.xy-float2(30,44)) && all(at<roomThen.xy+roomThen.zw+float2(30,15));
 float4 f=then?roomThen:roomNow;
 return f.z>0 && all(at>=f.xy) && all(at<f.xy+f.zw);
}
// Floor that is drawn at full resolution: not under a score panel or a thing that is part of the drawing (alpha 1).
bool roomFine(float2 at){
 int3 p=int3(clamp(int2(floor(at)),0,int2(roomPage)-1),0);
 return roomOn>.5 && roomFloorAt(at) && roomArt.Load(p).a<.75 && (protectionMap.Load(p)&40u)==0;
}
// at: page position; page: the lit page's own pixel there, linear.
float3 roomPixel(float2 at,float3 page){
 if(!roomFine(at))return page;
 float2 uv=at/roomPage,t=1/roomLayer,px=1/roomPage;
 float4 b=roomBase.SampleLevel(linearSampler,uv,0);
 float2 slope=float2(roomBase.SampleLevel(linearSampler,uv+float2(t.x,0),0).a-roomBase.SampleLevel(linearSampler,uv-float2(t.x,0),0).a,
                     roomBase.SampleLevel(linearSampler,uv+float2(0,t.y),0).a-roomBase.SampleLevel(linearSampler,uv-float2(0,t.y),0).a)
              *.5*roomLayer/roomPage;
 float3 light=roomLit(uv);
 float4 around=float4(dot(roomLit(uv-float2(px.x*2.5,0)),.3333),dot(roomLit(uv+float2(px.x*2.5,0)),.3333),
                      dot(roomLit(uv-float2(0,px.y*2.5)),.3333),dot(roomLit(uv+float2(0,px.y*2.5)),.3333));
 float2 toward=float2(around.y-around.x,around.w-around.z)/(dot(around,.25)+.12)*3.2;
 toward/=max(1,length(toward));
 float3 c=roomShade(b.rgb,slope,roomFinish.SampleLevel(linearSampler,uv,0),light,toward);
 // Tubes and screens spill onto the floor beside them.
 float3 halo=0;
 [unroll]for(int i=0;i<4;++i){
  float2 o=float2(i&1?1:-1,i&2?1:-1)*px;
  halo+=roomLamps.SampleLevel(linearSampler,uv+o*2,2).rgb*.16+roomLamps.SampleLevel(linearSampler,uv+o*5,3.4).rgb*.14;
 }
 c+=halo*(b.rgb*2.4+.012);
 // Whatever else is drawn on the page (numbers, sparks, marks) stays as it was drawn.
 int3 p=int3(clamp(int2(floor(at)),0,int2(roomPage)-1),0);
 float4 own=roomLight.Load(p);
 float3 off=abs(sqrt(max(page,0))-sqrt(max(roomLinear(roomArt.Load(p).rgb)*own.rgb/max(own.a,.004),0)));
 // Strong light flattens the paint's own contrast on the page, so more is allowed for where it is bright.
 float limit=.10+.17*sqrt(max(page.r,max(page.g,page.b)));
 return lerp(c,page,smoothstep(limit,limit*1.8,max(off.r,max(off.g,off.b))));
}
