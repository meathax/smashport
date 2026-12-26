#pragma once
// The full-resolution arena floor of the enhanced picture. It stays the arcade's own drawing, enlarged along its lines and
// given metal, stone or mud under the light of the page (room_surface.hlsli, room_shade.hlsli). Everything is worked out from
// the player's own ROM while the game runs, and nothing here reads or changes the game. Walls, doors, score panels and
// figures are not touched: they keep the arcade's pixels.
#include "resident_bytecode.hpp"
#include <d3d11.h>
#include <wrl/client.h>
#include <algorithm>
#include <array>
#include <bitset>
#include <cstdint>
#include <cstring>
#include <span>
#include <stdexcept>
#include <string>
#include <vector>

namespace stv::host {
class RoomLayer {
    template<typename T> using Ptr = Microsoft::WRL::ComPtr<T>;
    struct Picture {
        Ptr<ID3D11Texture2D> tex;
        Ptr<ID3D11ShaderResourceView> srv;
        Ptr<ID3D11RenderTargetView> rtv;
        int w{},h{};
    };
public:
    // Must match cbuffer Room in resident_room.hlsl and resident_display.hlsl.
    struct Room {
        float page[2]{},layer[2]{};
        std::array<float,4> now{},then{};     // floor of this room and of the one being left, page pixels
        float world[2]{};
        uint32_t margin{},themes{};           // themes: this room | the other << 8 | laid with plates << 16 (other: << 17)
        float wear[2]{},wearThen[2]{};
        uint32_t linearPage{};
        float on{};
        uint32_t glides{};
        uint32_t unused{};
        bool operator==(const Room&) const = default;
    };
    static_assert(sizeof(Room)==96);
private:
    Ptr<ID3D11VertexShader> vs;
    Ptr<ID3D11PixelShader> guidePS,wearPS,surfacePS,lightPS;
    Ptr<ID3D11RasterizerState> raster;
    Ptr<ID3D11SamplerState> linear;
    Ptr<ID3D11Buffer> constants;
    Ptr<ID3D11Texture2D> bareTex;
    Ptr<ID3D11ShaderResourceView> bareSrv;
    Picture art,lines,lamps,wearA,wearB,wearC,base,finish,light;
    // The drawing changes in small places only (digits, a lamp, a mine), so it is kept in cells and only theirs are redone.
    static constexpr int kCellW=64,kCellH=32,kAcross=16,kDown=16,kReach=4;   // reach: page pixels a surface looks around itself
    std::vector<uint16_t> bare;               // the drawing without figures, as last uploaded
    std::vector<uint32_t> pens;               // its colours
    std::array<std::bitset<4096>,kAcross*kDown> uses;   // colours in each cell
    std::bitset<kAcross*kDown> stale;
    int bareW{},bareH{};
    Room room{},drawn{};
    bool given{},shown{};
    int most{};                               // surface pixels per page pixel at most

    static void require(HRESULT result,const char* what){
        if(FAILED(result))throw std::runtime_error(std::string("Room surfaces: ")+what);
    }
    static void picture(ID3D11Device* device,int w,int h,DXGI_FORMAT format,bool mips,Picture& out){
        if(out.tex && out.w==w && out.h==h)return;
        out={};
        D3D11_TEXTURE2D_DESC d{};
        d.Width=UINT(w);d.Height=UINT(h);d.MipLevels=mips?6:1;d.ArraySize=1;d.Format=format;d.SampleDesc.Count=1;
        d.BindFlags=D3D11_BIND_SHADER_RESOURCE|D3D11_BIND_RENDER_TARGET;
        if(mips)d.MiscFlags=D3D11_RESOURCE_MISC_GENERATE_MIPS;
        require(device->CreateTexture2D(&d,nullptr,&out.tex),"layer");
        require(device->CreateShaderResourceView(out.tex.Get(),nullptr,&out.srv),"layer view");
        require(device->CreateRenderTargetView(out.tex.Get(),nullptr,&out.rtv),"layer target");
        out.w=w;out.h=h;
    }
    static void pass(ID3D11DeviceContext* ctx,ID3D11PixelShader* ps,std::initializer_list<const Picture*> targets,
                     UINT first,std::initializer_list<ID3D11ShaderResourceView*> inputs,std::span<const D3D11_RECT> parts={}){
        ID3D11RenderTargetView* to[4]{};UINT n=0;
        for(const auto* t:targets)to[n++]=t->rtv.Get();
        const auto& size=**targets.begin();
        const D3D11_VIEWPORT v{0,0,float(size.w),float(size.h),0,1};
        ctx->OMSetRenderTargets(n,to,nullptr);ctx->RSSetViewports(1,&v);
        ctx->PSSetShaderResources(first,UINT(inputs.size()),inputs.begin());
        ctx->PSSetShader(ps,nullptr,0);
        const D3D11_RECT all{0,0,size.w,size.h};
        if(parts.empty()){ctx->RSSetScissorRects(1,&all);ctx->Draw(3,0);}
        for(const auto& part:parts){ctx->RSSetScissorRects(1,&part);ctx->Draw(3,0);}
        constexpr ID3D11ShaderResourceView* none[12]{};
        ctx->OMSetRenderTargets(0,nullptr,nullptr);ctx->PSSetShaderResources(first,UINT(inputs.size()),none);
    }

public:
    void start(ID3D11Device* device){
        require(device->CreateVertexShader(resident_shader::roomVS,sizeof resident_shader::roomVS,nullptr,&vs),"vertex shader");
        const auto shader=[&](const auto& code,Ptr<ID3D11PixelShader>& dst){
            require(device->CreatePixelShader(code,sizeof code,nullptr,&dst),"pixel shader");
        };
        shader(resident_shader::roomGuidePS,guidePS);shader(resident_shader::roomWearPS,wearPS);
        shader(resident_shader::roomSurfacePS,surfacePS);shader(resident_shader::roomLightPS,lightPS);
        D3D11_RASTERIZER_DESC r{};
        r.FillMode=D3D11_FILL_SOLID;r.CullMode=D3D11_CULL_NONE;r.DepthClipEnable=TRUE;r.ScissorEnable=TRUE;
        require(device->CreateRasterizerState(&r,&raster),"raster state");
        D3D11_SAMPLER_DESC s{};
        s.Filter=D3D11_FILTER_MIN_MAG_MIP_LINEAR;s.AddressU=s.AddressV=s.AddressW=D3D11_TEXTURE_ADDRESS_CLAMP;s.MaxLOD=D3D11_FLOAT32_MAX;
        require(device->CreateSamplerState(&s,&linear),"sampler");
        D3D11_BUFFER_DESC c{};
        c.ByteWidth=sizeof(Room);c.Usage=D3D11_USAGE_DYNAMIC;c.BindFlags=D3D11_BIND_CONSTANT_BUFFER;c.CPUAccessFlags=D3D11_CPU_ACCESS_WRITE;
        require(device->CreateBuffer(&c,nullptr,&constants),"constants");
    }
    // The machine's page without its moving figures (Machine::presentation_back). An empty page turns the surfaces off.
    void page(ID3D11Device* device,ID3D11DeviceContext* ctx,std::span<const uint16_t> pixels,int stride,int w,int h,std::span<const uint32_t> colours){
        given=w>0 && h>0 && pixels.size()>=size_t(h-1)*stride+w && colours.size()>=4096;
        if(!given)return;
        if(w!=bareW || h!=bareH){
            D3D11_TEXTURE2D_DESC d{};
            d.Width=UINT(w);d.Height=UINT(h);d.MipLevels=d.ArraySize=1;d.Format=DXGI_FORMAT_R16_UINT;d.SampleDesc.Count=1;d.BindFlags=D3D11_BIND_SHADER_RESOURCE;
            require(device->CreateTexture2D(&d,nullptr,bareTex.ReleaseAndGetAddressOf()),"page");
            require(device->CreateShaderResourceView(bareTex.Get(),nullptr,bareSrv.ReleaseAndGetAddressOf()),"page view");
            bare.assign(size_t(w)*h,0xffff);pens.assign(4096,0);bareW=w;bareH=h;
        }
        bool moved=false;std::bitset<kAcross*kDown> fresh;
        for(int y=0;y<h;++y){
            auto* have=bare.data()+size_t(y)*w;const auto* now=pixels.data()+size_t(y)*stride;
            if(!std::memcmp(have,now,size_t(w)*sizeof(uint16_t)))continue;
            for(int x=0,cell=y/kCellH*kAcross;x<w;x+=kCellW,++cell){
                const size_t n=size_t(std::min(kCellW,w-x))*sizeof(uint16_t);
                if(std::memcmp(have+x,now+x,n)){std::memcpy(have+x,now+x,n);fresh.set(size_t(cell));}
            }
            moved=true;
        }
        if(moved){
            ctx->UpdateSubresource(bareTex.Get(),0,nullptr,bare.data(),UINT(w)*2,0);
            for(size_t cell=0;cell<fresh.size();++cell)if(fresh[cell]){
                auto& set=uses[cell];set.reset();
                const int left=int(cell%kAcross)*kCellW,top=int(cell/kAcross)*kCellH;
                for(int y=top;y<std::min(top+kCellH,h);++y)for(int x=left;x<std::min(left+kCellW,w);++x)set.set(bare[size_t(y)*w+x]&4095u);
            }
            stale|=fresh;
        }
        // Colours that only figures use may cycle without a redraw of the room.
        if(std::memcmp(pens.data(),colours.data(),4096*sizeof(uint32_t))){
            std::bitset<4096> cycled;
            for(unsigned i=0;i<4096;++i)if(pens[i]!=colours[i]){pens[i]=colours[i];cycled.set(i);}
            for(size_t cell=0;cell<stale.size();++cell)if(!stale[cell] && (uses[cell]&cycled).any())stale.set(cell);
        }
    }
    // Where the room lies on the page this frame. quality 0: the page keeps its own pixels; 1: smaller surfaces.
    void place(const Room& next,int quality){room=next;most=quality>1?6:3;if(quality<1)room.on=0;}
    bool wanted() const {return given && room.on>0;}
    void hide(){shown=false;}
    bool active() const {return shown;}       // this frame shows them

    // Before the final picture: the surfaces when they changed, the light every time.
    void render(ID3D11Device* device,ID3D11DeviceContext* ctx,ID3D11ShaderResourceView* page,ID3D11ShaderResourceView* palette,
                ID3D11ShaderResourceView* lit,ID3D11ShaderResourceView* hdr,ID3D11ShaderResourceView* tags,ID3D11ShaderResourceView* behind,
                ID3D11ShaderResourceView* behindHdr,int pageW,int pageH,int shownW,int shownH){
        shown=wanted() && page && palette && lit && shownW>=pageW*3/2;
        if(!shown)return;
        const int scale=std::min(most,shownH>1700?6:shownH>1250?5:4);
        room.page[0]=float(pageW);room.page[1]=float(pageH);
        room.layer[0]=float(pageW*scale);room.layer[1]=float(pageH*scale);
        room.linearPage=hdr?1u:0u;
        room.glides=tags && behind && (!hdr || behindHdr)?1u:0u;
        Room same=drawn;same.linearPage=room.linearPage;same.glides=room.glides;
        const bool anew=!(same==room) || !base.tex;
        picture(device,pageW,pageH,DXGI_FORMAT_R8G8B8A8_UNORM,false,art);
        picture(device,pageW,pageH,DXGI_FORMAT_R16G16B16A16_FLOAT,false,lines);
        picture(device,pageW,pageH,DXGI_FORMAT_R16G16B16A16_FLOAT,true,lamps);
        picture(device,pageW,pageH,DXGI_FORMAT_R16G16B16A16_FLOAT,false,light);
        for(auto* p:{&wearA,&wearB,&wearC})picture(device,pageW*scale,pageH*scale,DXGI_FORMAT_R8G8B8A8_UNORM,false,*p);
        picture(device,pageW*scale,pageH*scale,DXGI_FORMAT_R8G8_UNORM,false,finish);
        picture(device,pageW*scale,pageH*scale,DXGI_FORMAT_R16G16B16A16_FLOAT,false,base);
        D3D11_MAPPED_SUBRESOURCE m{};
        require(ctx->Map(constants.Get(),0,D3D11_MAP_WRITE_DISCARD,0,&m),"constants");
        std::memcpy(m.pData,&room,sizeof room);ctx->Unmap(constants.Get(),0);
        auto* cb=constants.Get();ctx->PSSetConstantBuffers(0,1,&cb);
        auto* s=linear.Get();ctx->PSSetSamplers(0,1,&s);
        ctx->RSSetState(raster.Get());ctx->IASetInputLayout(nullptr);ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        ctx->OMSetBlendState(nullptr,nullptr,~0u);ctx->OMSetDepthStencilState(nullptr,0);ctx->VSSetShader(vs.Get(),nullptr,0);
        // The figures move every frame, so what they cover is always read afresh.
        pass(ctx,guidePS.Get(),{&art,&lines,&lamps},0,{page,bareSrv.Get(),palette});
        ctx->GenerateMips(lamps.srv.Get());
        if(anew || stale.any()){
            std::vector<D3D11_RECT> parts;
            if(anew)pass(ctx,wearPS.Get(),{&wearA,&wearB,&wearC},0,{});
            else for(int row=0;row<kDown;++row)for(int cell=0;cell<kAcross;++cell)if(stale[size_t(row*kAcross+cell)]){
                const int first=cell;
                while(cell+1<kAcross && stale[size_t(row*kAcross+cell+1)])++cell;
                const int shift=int(room.margin);
                parts.push_back({std::max(first*kCellW+shift-kReach,0)*scale,std::max(row*kCellH-kReach,0)*scale,
                                 std::min((cell+1)*kCellW+shift+kReach,pageW)*scale,std::min((row+1)*kCellH+kReach,pageH)*scale});
            }
            pass(ctx,surfacePS.Get(),{&base,&finish},1,{bareSrv.Get(),nullptr,art.srv.Get(),lines.srv.Get(),nullptr,nullptr,
                 wearA.srv.Get(),wearB.srv.Get(),wearC.srv.Get()},parts);
            drawn=room;stale.reset();
        }
        pass(ctx,lightPS.Get(),{&light},3,{art.srv.Get(),nullptr,lit,hdr,nullptr,nullptr,nullptr,tags,behind,behindHdr});
    }
    // Surfaces, light and constants for the final picture (resident_display.hlsl, t30-t34, b10). The constants also say where
    // the floor lies when no surfaces are shown (on: 0).
    void bind(ID3D11DeviceContext* ctx,bool on){
        ID3D11ShaderResourceView* views[5]{};
        if(on && shown){
            views[0]=base.srv.Get();views[1]=finish.srv.Get();views[2]=light.srv.Get();views[3]=art.srv.Get();views[4]=lamps.srv.Get();
        }
        ctx->PSSetShaderResources(30,5,views);
        Room said=room;if(!on || !shown)said.on=0;
        D3D11_MAPPED_SUBRESOURCE m{};
        require(ctx->Map(constants.Get(),0,D3D11_MAP_WRITE_DISCARD,0,&m),"constants");
        std::memcpy(m.pData,&said,sizeof said);ctx->Unmap(constants.Get(),0);
        auto* cb=constants.Get();ctx->PSSetConstantBuffers(10,1,&cb);
    }
};
} // namespace stv::host
