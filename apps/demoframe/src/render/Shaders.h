#pragma once

namespace df::detail {
inline constexpr char shaders[] = R"hlsl(
cbuffer Settings : register(b0) {
    float4 canvas;           // target size, design scale, theme
    float4 solids[3];        // [left, top, right, bottom) in source pixels
    float4 blurs[3];
    float4 blurAxis;
    float4 card;             // origin and size in output pixels
    float4 visibleUV;        // crop in normalized, protected texture space
    float4 arrow;            // hotspot, scale, visible
    float4 click;            // hotspot, age, button
    float4 label;            // watermark bounds, width 0 to disable
};
Texture2D<float4> picture : register(t0);
Texture2D<float4> textMap : register(t1);
SamplerState linearClamp : register(s0);

float4 fullScreenVertex(uint id : SV_VertexID) : SV_Position {
    return float4(id == 1 ? 3.0 : -1.0, id == 2 ? -3.0 : 1.0, 0, 1);
}
float4 resizeImage(float4 pos : SV_Position) : SV_Target {
    return float4(picture.SampleLevel(linearClamp, pos.xy / canvas.xy, 0).rgb, 1);
}
bool inside(float2 p, float4 rect) {
    return all(p >= rect.xy) && all(p < rect.zw);
}
bool masked(float2 p) {
    return inside(p, solids[0]) || inside(p, solids[1]) || inside(p, solids[2]);
}
float4 solidMask(float4 pos : SV_Position) : SV_Target {
    if (masked(pos.xy)) return float4(.105,.12,.17,1);
    return float4(picture.Load(int3(pos.xy,0)).rgb, 1);
}
float4 strongBlur(float4 pos : SV_Position) : SV_Target {
    // Solids have already been overwritten. Never mix neighboring clear
    // pixels into a blur, or soften the edge of a solid overlapping it.
    if (masked(pos.xy)) return float4(.105,.12,.17,1);
    float4 r = inside(pos.xy, blurs[0]) ? blurs[0] :
               inside(pos.xy, blurs[1]) ? blurs[1] : blurs[2];
    if (!inside(pos.xy,r)) return float4(picture.Load(int3(pos.xy,0)).rgb, 1);
    float3 sum = 0;
    [loop] for (int i = -15; i <= 15; ++i) {
        float2 p = clamp(pos.xy + blurAxis.xy * i, r.xy + .5, r.zw - .5);
        sum += picture.SampleLevel(linearClamp, p / canvas.xy, 0).rgb;
    }
    return float4(lerp(sum/31., float3(.18,.2,.25), .25), 1);
}

float roundedBox(float2 p, float2 halfSize, float radius) {
    float2 q = abs(p) - halfSize + radius;
    return length(max(q, 0.)) + min(max(q.x,q.y), 0.) - radius;
}
float3 background(float2 uv) {
    float3 a,b,c;
    if (canvas.w < .5) {
        a=float3(99,102,241)/255.; b=float3(168,85,247)/255.; c=float3(.92,.7,1.);
    } else if (canvas.w < 1.5) {
        a=float3(3,105,161)/255.; b=float3(34,211,238)/255.; c=float3(.55,.98,1.);
    } else if (canvas.w < 2.5) {
        a=float3(249,115,22)/255.; b=float3(236,72,153)/255.; c=float3(1.,.81,.46);
    } else if (canvas.w < 3.5) {
        a=float3(5,150,105)/255.; b=float3(94,234,212)/255.; c=float3(.74,1.,.83);
    } else {
        a=float3(17,24,39)/255.; b=float3(51,65,85)/255.; c=float3(.36,.5,.67);
    }
    float3 base = lerp(a,b,smoothstep(0.,1.,uv.x*.65 + uv.y*.35));
    return lerp(base,c,.52*(1.-smoothstep(.02,.72,length((uv - float2(.93,.07))*float2(1.,1.3)))));
}
// Two triangular wings form a familiar pointer with the exact click hotspot at (0,0).
float edgeDist(float2 p, float2 a, float2 b) {
    float2 e = b-a;
    return dot(p-a, float2(e.y,-e.x)) / length(e);
}
float wing(float2 p, float2 a, float2 b, float2 c) {
    return max(edgeDist(p,a,b),max(edgeDist(p,b,c),edgeDist(p,c,a)));
}
float arrowDistance(float2 p) {
    float2 v = float2(6.5,14.);
    float blade = min(wing(p,0,float2(17.,12.),v),wing(p,0,v,float2(1.,21.)));
    float2 d = p - float2(8.25,17.);
    float2 stem = float2(dot(d,float2(.8944,-.4472)),dot(d,float2(.4472,.8944)));
    return min(blade, roundedBox(stem,float2(2.,6.5),.55));
}
float4 composeImage(float4 pos : SV_Position) : SV_Target {
    float2 p = pos.xy;
    float k = canvas.z;
    float2 halfSize = card.zw * .5;
    float2 local = p - card.xy - halfSize;
    float radius = min(18.*k,min(halfSize.x,halfSize.y)*.3);
    float d = roundedBox(local, halfSize, radius);
    float3 color = 0;
    if (d > -1.) {
        color = background(p / canvas.xy);
        float s = roundedBox(local - float2(0.,10.*k),halfSize,radius);
        color *= 1. - .36*exp2(-max(0.,s)/(15.*k));
    }
    if (d < 1.) {
        float2 uv = visibleUV.xy + (p-card.xy) / card.zw * visibleUV.zw;
        float3 sourceColor = picture.SampleLevel(linearClamp,uv,0).rgb;
        color = lerp(color,sourceColor,saturate(.5-d));
    }
    if (click.w > 0. && d < 0.) {
        float r = length(p - click.xy)/k;
        float ring = abs(r - (7. + 31.*(1.-(1.-click.z)*(1.-click.z))));
        float3 ink = click.w > 1.5 ? float3(1.,.49,.18) : float3(.10,.62,1.);
        color = lerp(color,ink,(1.-click.z)*(.18+.82*saturate((2.4-ring)*k)));
    }
    if (arrow.w > .5 && all(abs(p - arrow.xy) < 32.*arrow.z + 3.)) {
        float2 q = (p-arrow.xy)/arrow.z;
        float shadow = arrowDistance(q-float2(.6,1.7))*arrow.z;
        float sd = arrowDistance(q)*arrow.z;
        color *= 1.-.33*saturate((4.-shadow)*.22);
        color = lerp(color, float3(.055,.068,.1), saturate(.5 - sd + 1.5*arrow.z));
        color = lerp(color, float3(1,1,1), saturate(.5 - sd));
    }
    if (label.z > 0.) {
        float2 q = p-label.xy;
        float box = roundedBox(q-.5*label.zw, .5*label.zw + float2(10.,3.)*k, 7.*k);
        color *= 1. - .56*saturate(.5-box);
        if (all(q >= 0.) && all(q < label.zw)) {
            float gray = textMap.SampleLevel(linearClamp, q/label.zw,0).r;
            color = lerp(color,float3(1,1,1),gray*.96);
        }
    }
    return float4(color,1);
}
)hlsl";
}
