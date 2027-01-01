struct Camera { front:vec4f, right:vec4f, up:vec4f, lens:vec4f, boxes:array<vec4f,4>, fade:vec4f }
@group(0) @binding(0) var<uniform> cam:Camera;
@group(0) @binding(1) var s:sampler;
@group(0) @binding(2) var day:texture_2d<f32>;
@group(0) @binding(3) var night:texture_2d<f32>;
@group(0) @binding(4) var a:texture_2d<f32>;
@group(0) @binding(5) var b:texture_2d<f32>;
@group(0) @binding(6) var c:texture_2d<f32>;
@group(0) @binding(7) var region:texture_2d<f32>;
@group(0) @binding(8) var medium:texture_2d<f32>;
@group(0) @binding(9) var fine:texture_2d<f32>;
@group(0) @binding(10) var aerial:texture_2d<f32>;
fn mapLayer(tex:texture_2d<f32>,ll:vec2f,index:u32,base:vec4f)->vec4f{
 let box=cam.boxes[index];
 let delta=ll-box.xy;
 let p=vec2f(delta.x-360*round(delta.x/360),-delta.y)/box.zw;
 let edge=max(abs(p.x),abs(p.y));
 if(edge>=.5||cam.fade[index]==0){return base;}
 let uv=p+.5;
 var color=textureSampleLevel(tex,s,uv,0).rgb;
 if(index>=2u){
 let px=1./vec2f(textureDimensions(tex));
 let blur=(textureSampleLevel(tex,s,uv+vec2f(px.x,0),0).rgb+textureSampleLevel(tex,s,uv-vec2f(px.x,0),0).rgb+textureSampleLevel(tex,s,uv+vec2f(0,px.y),0).rgb+textureSampleLevel(tex,s,uv-vec2f(0,px.y),0).rgb)*.25;
 color=clamp(color+(color-blur)*.68,vec3f(0),vec3f(1));
 }
 var alpha=(1-smoothstep(.36,.5,edge))*cam.fade[index];
 if(index==3u){
 // Feather the aerial override radially and match it to the regional exposure.
 alpha=cam.fade[index]*(1-smoothstep(.20,.50,length(p)));
 color=color*vec3f(.83,.79,.73);
 }
 return mix(base,vec4f(color,1),alpha);
}
@vertex fn vs(@builtin(vertex_index) i:u32)->@builtin(position) vec4f{
 return vec4f(f32((i<<1u)&2u)*2-1,f32(i&2u)*2-1,0,1);
}
fn crop(tex:texture_2d<f32>, offset:vec2f,h:f32,base:vec3f)->vec3f{
 let p=offset/(2*h);
 let blend=1-smoothstep(0.36,0.5,max(abs(p.x),abs(p.y)));
 return mix(base,textureSampleLevel(tex,s,p+0.5,0).rgb*vec3f(.85,.78,.69),blend);
}
@fragment fn fs(@builtin(position) pos:vec4f)->@location(0) vec4f{
 let size=cam.lens.xy;
 let xy=(pos.xy-size*.5)/size.y-vec2f(cam.lens.z,0);
 let r2=dot(xy,xy);
 let d=cam.front.w;
 let k=cam.right.w;
 let ray=normalize(-cam.front.xyz+k*(cam.right.xyz*xy.x-cam.up.xyz*xy.y));
 let along=-dot(ray,cam.front.xyz);
 let disc=1-d*d*k*k*r2/(1+k*k*r2);
 let bg=vec3f(.012,.020,.039)+vec3f(.025,.055,.105)*exp(-2*r2);
 let blue=vec3f(.20,.51,.87);
 if(disc<0){
 let grid=pos.xy/3.5;
 let cell=floor(grid);
 let p=fract(vec3f(cell.xyx)*vec3f(.1031,.103,.0973));
 let j=p+dot(p,p.yzx+33.33);
 let seed=fract((j.x+j.y)*j.z);
 let stars=pow(seed,130.)*.46*exp(-10.*dot(fract(grid)-.5,fract(grid)-.5));
 return vec4f(bg+stars+blue*(.46*exp(25*disc)+.085*exp(4*disc)),1);
 }
 let n=normalize(cam.front.xyz*d+ray*((d*d-1)/(along*d+sqrt(disc))));
 let ll=vec2f(atan2(n.y,n.x),asin(clamp(n.z,-1,1)))*57.29578;
 let uv=ll/vec2f(360,-180)+.5;
 var land=textureSampleLevel(day,s,uv,0).rgb;
 if(d<2.6){land=mix(land,mapLayer(region,ll,0u,vec4f(land,0)).rgb,1-smoothstep(1.9,2.6,d));}
 let light=textureSampleLevel(night,s,uv,0).r;
 let offset=(ll-vec2f(31.2357,30.0444))*vec2f(.86564,-1);
 if(d<1.18){
 let detail=crop(c,offset,.12,crop(b,offset,.6,crop(a,offset,3,land)));
 land=mix(detail,land,smoothstep(1.05,1.18,d));
 }
 let sun=smoothstep(-.27,.7,dot(n,normalize(vec3f(-.84,.68,.27))));
 let close=1-smoothstep(1.005,1.2,d);
 let rim=pow(1-sqrt(disc),3);
 let lit=land*(vec3f(.17,.27,.42)+sun*.72)+vec3f(1,.56,.22)*pow(light,1.1)*(1.85-sun)+blue*(rim*.9+.045);
 let detail=1-smoothstep(2.1,3.,max(abs(offset.x),abs(offset.y)));
 var surface=vec4f(land,detail);
 if(d<1.16){
 if(detail<.01){ surface=mapLayer(medium,ll,1u,surface); }
 surface=mapLayer(fine,ll,2u,surface);
 let wm=vec2f(ll.x,asinh(tan(radians(ll.y)))/3.14159265);
 surface=mapLayer(aerial,wm,3u,surface);
 }
 let city=mix(vec3f(.028,.064,.11)+land*.09,surface.rgb*vec3f(.72,.75,.8),surface.a);
 let rgb=mix(lit,city,close);
 return vec4f(rgb,1);
}
