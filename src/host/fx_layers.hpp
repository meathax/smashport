#pragma once
// Full-resolution effects of the enhanced picture: filmed blasts and ground fire, lit pieces of meat and steel, blood in
// flight, sparks, flashes and the room's stain film. The looks are in resident_fx.hlsl; the film sheets are in
// effects.fxpack beside the player (tools/fx/pack_effects.py). The particles themselves are simulated by the native passes
// (resident_effects.hlsl), which also keep drawing them at page resolution when the file is missing.
#include "resident_bytecode.hpp"
#include "stv/zip.hpp"
#include <d3d11.h>
#include <wrl/client.h>
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <future>
#include <memory>
#include <span>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <vector>

namespace stv::host {
class FxLayers {
    template<typename T> using Ptr = Microsoft::WRL::ComPtr<T>;
    struct Picture {
        Ptr<ID3D11Texture2D> tex;
        Ptr<ID3D11ShaderResourceView> srv;
        Ptr<ID3D11RenderTargetView> rtv;
    };
    // Must match cbuffer FxFrame in fx_common.hlsli and FxDecal in resident_effects.hlsl.
    struct Frame {
        float layer[2],film[2],anchor[2],scale,clock;
        float aspect,lag;
        uint32_t pass,first,flags;
        float time,pad[2];
    } frame{};
    static_assert(sizeof(Frame)==64);
    static constexpr unsigned kDecalBytes=48,kDecals=2048;
    static constexpr unsigned kFireFirst=1696,kGoreFirst=3744,kPoolSlots=5792;   // particlePool ranges, resident_effects.hlsl
    static constexpr unsigned kSheets=9;
    static constexpr float kFilmScale=4.f,kMarginX=40.f,kMarginTop=50.f,kMarginBottom=20.f;
    static constexpr float kLongestRun=10.f;   // no mark takes longer than this to run out, seconds
    // Readability: the floor clears itself while the fight goes on. Seconds until a third is left.
    static constexpr float kLitterDark=2.5f,kLitterGone=3.5f;   // resting pieces: colour, cover
    static constexpr float kBloodThins=50.f,kSootThins=35.f,kDryTick=.5f;
    enum Flag : uint32_t { On=1, FilmUsed=2, Airborne=4, Calm=8, Still=16 };

    struct Sheets { std::array<Ptr<ID3D11ShaderResourceView>,kSheets> views; std::string error; };
    std::future<Sheets> loading;
    std::array<Ptr<ID3D11ShaderResourceView>,kSheets> sheets;
    std::string problem;
    bool loaded{};

    Ptr<ID3D11VertexShader> cardVS,markVS,fullVS;
    Ptr<ID3D11PixelShader> cardPS,markPS,settlePS;
    Ptr<ID3D11BlendState> over,stampBlend,settleBlend,dryBlend;
    Ptr<ID3D11RasterizerState> raster;
    Ptr<ID3D11SamplerState> linear;
    Ptr<ID3D11Buffer> constants,decals,decalArgs;
    Ptr<ID3D11UnorderedAccessView> decalUav;
    Ptr<ID3D11ShaderResourceView> decalSrv;

    Picture layers[3];                        // under the figures, over them, and the fire over them
    Picture solids,fluids,fresh[2];           // the room's film
    unsigned freshNow{};
    int filmW{},filmH{},floorX{},floorY{},floorW{},floorH{};
    float anchorX{},anchorY{};                // room coordinates of the film's first pixel, page pixels
    float clock{},runsUntil{},fadedAt{},driedAt{},aspect{1.2f},drawnLag{-2.f};
    uint64_t drawnFrame{~uint64_t(0)};
    bool placed{},used{},live{};

    static void require(HRESULT result,const char* what){
        if(FAILED(result))throw std::runtime_error(std::string("Full-resolution effects: ")+what);
    }

    static Sheets load(Ptr<ID3D11Device> device,std::filesystem::path file){
        static constexpr const char* names[kSheets]{"blast_fire","blast_light","blast_motion","blood_edge","blood_shape",
                                                    "gib_colour","gib_normal","ground_fire","ground_motion"};
        Sheets out;
        try{
            std::ifstream in(file,std::ios::binary|std::ios::ate);
            if(!in)throw std::runtime_error("effects.fxpack not found");
            const auto bytes=in.tellg();
            if(bytes<=0 || uint64_t(bytes)>max_archive_size)throw std::runtime_error("effects.fxpack has a bad size");
            std::vector<u8> data(static_cast<size_t>(bytes));
            in.seekg(0);
            if(!in.read(reinterpret_cast<char*>(data.data()),bytes))throw std::runtime_error("effects.fxpack cannot be read");
            const auto zip=std::make_unique<ZipArchive>();
            if(const auto s=zip->open({data.data(),data.size()});!s)throw std::runtime_error(s.message);
            const auto entry=[&](const std::string& name){
                unsigned at=0;
                while(at<zip->count && name!=zip->entries[at].name)++at;
                return at;
            };
            for(unsigned i=0;i<kSheets;++i){
                // The layers of a large sheet are spread over several entries: name, name+1, name+2 ...
                D3D11_TEXTURE2D_DESC d{};
                std::vector<std::vector<u8>> pages;
                std::vector<D3D11_SUBRESOURCE_DATA> parts;
                for(unsigned page=0;page<8;++page){
                    const std::string name=std::string(names[i])+(page?"+"+std::to_string(page):"")+".tex";
                    const unsigned at=entry(name);
                    if(at==zip->count){if(!page)throw std::runtime_error("effects.fxpack lacks "+name);break;}
                    auto& raw=pages.emplace_back(zip->entries[at].size);
                    if(const auto s=zip->extract(at,{raw.data(),raw.size()});!s)throw std::runtime_error(s.message);
                    constexpr size_t header=28;
                    if(raw.size()<header || std::memcmp(raw.data(),"STVFXTEX",8))throw std::runtime_error(name+" is not a texture");
                    D3D11_TEXTURE2D_DESC own{};
                    const auto word=[&](unsigned n){return le32(raw.data()+8+n*4);};
                    own.Format=DXGI_FORMAT(word(0));own.Width=word(1);own.Height=word(2);own.ArraySize=word(3);own.MipLevels=word(4);
                    if((own.Format!=DXGI_FORMAT_BC5_UNORM && own.Format!=DXGI_FORMAT_BC7_UNORM && own.Format!=DXGI_FORMAT_BC7_UNORM_SRGB) ||
                       !own.Width || !own.Height || own.Width>8192 || own.Height>8192 || !own.ArraySize || own.ArraySize>16 || !own.MipLevels || own.MipLevels>14 ||
                       (page && (own.Format!=d.Format || own.Width!=d.Width || own.Height!=d.Height || own.MipLevels!=d.MipLevels)))
                        throw std::runtime_error(name+" has an unexpected layout");
                    own.ArraySize+=d.ArraySize;
                    size_t next=header;
                    for(unsigned layer=d.ArraySize;layer<own.ArraySize;++layer)for(unsigned mip=0;mip<own.MipLevels;++mip){
                        const unsigned across=std::max(1u,((own.Width>>mip)+3)/4),down=std::max(1u,((own.Height>>mip)+3)/4);
                        const size_t size=size_t(across)*down*16;   // every format here has 16-byte blocks
                        if(next+size>raw.size())throw std::runtime_error(name+" is cut short");
                        parts.push_back({raw.data()+next,across*16,0});
                        next+=size;
                    }
                    d=own;
                }
                d.SampleDesc.Count=1;d.Usage=D3D11_USAGE_IMMUTABLE;d.BindFlags=D3D11_BIND_SHADER_RESOURCE;
                Ptr<ID3D11Texture2D> tex;
                require(device->CreateTexture2D(&d,parts.data(),&tex),names[i]);
                require(device->CreateShaderResourceView(tex.Get(),nullptr,&out.views[i]),names[i]);
            }
        }catch(const std::exception& e){out.error=e.what();}
        return out;
    }

    static void picture(ID3D11Device* device,int w,int h,DXGI_FORMAT format,bool mips,Picture& out){
        out={};
        D3D11_TEXTURE2D_DESC d{};
        d.Width=UINT(w);d.Height=UINT(h);d.MipLevels=mips?6:1;d.ArraySize=1;d.Format=format;d.SampleDesc.Count=1;
        d.BindFlags=D3D11_BIND_SHADER_RESOURCE|D3D11_BIND_RENDER_TARGET;
        if(mips)d.MiscFlags=D3D11_RESOURCE_MISC_GENERATE_MIPS;
        require(device->CreateTexture2D(&d,nullptr,&out.tex),"layer");
        require(device->CreateShaderResourceView(out.tex.Get(),nullptr,&out.srv),"layer view");
        require(device->CreateRenderTargetView(out.tex.Get(),nullptr,&out.rtv),"layer target");
    }
    void upload(ID3D11DeviceContext* ctx){
        D3D11_MAPPED_SUBRESOURCE m{};
        require(ctx->Map(constants.Get(),0,D3D11_MAP_WRITE_DISCARD,0,&m),"constants");
        std::memcpy(m.pData,&frame,sizeof frame);
        ctx->Unmap(constants.Get(),0);
    }
    // Common state of every pass here; the caller restores nothing but its own bindings.
    void begin(ID3D11DeviceContext* ctx,ID3D11Buffer* params,int w,int h){
        ID3D11Buffer* own=constants.Get();
        ctx->VSSetConstantBuffers(0,1,&params);ctx->PSSetConstantBuffers(0,1,&params);
        ctx->VSSetConstantBuffers(9,1,&own);ctx->PSSetConstantBuffers(9,1,&own);
        ID3D11SamplerState* samplers[]{linear.Get(),linear.Get()};
        ctx->VSSetSamplers(0,1,samplers);ctx->PSSetSamplers(0,2,samplers);
        ID3D11ShaderResourceView* views[kSheets];
        for(unsigned i=0;i<kSheets;++i)views[i]=sheets[i].Get();
        ctx->PSSetShaderResources(40,kSheets,views);
        const D3D11_VIEWPORT v{0,0,float(w),float(h),0,1};
        ctx->RSSetViewports(1,&v);ctx->RSSetState(raster.Get());
        ctx->IASetInputLayout(nullptr);ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        ctx->OMSetDepthStencilState(nullptr,0);
    }
    static void end(ID3D11DeviceContext* ctx){
        ID3D11ShaderResourceView* none[kSheets+2]{};
        ctx->PSSetShaderResources(40,kSheets+2,none);
        ctx->VSSetShaderResources(3,1,none);ctx->VSSetShaderResources(29,1,none);ctx->VSSetShaderResources(49,1,none);
        ctx->OMSetRenderTargets(0,nullptr,nullptr);
        ctx->OMSetBlendState(nullptr,nullptr,~0u);
    }

public:
    // Reads the sheets in the background; the first arena frame waits for them.
    void start(ID3D11Device* device){
        const auto shader=[&](const auto& code,auto& dst){
            using Kind=std::remove_reference_t<decltype(*dst.Get())>;
            if constexpr(std::is_same_v<Kind,ID3D11VertexShader>)require(device->CreateVertexShader(code,sizeof code,nullptr,&dst),"vertex shader");
            else require(device->CreatePixelShader(code,sizeof code,nullptr,&dst),"pixel shader");
        };
        shader(resident_shader::fxVS,cardVS);shader(resident_shader::fxMarkVS,markVS);shader(resident_shader::fxFullVS,fullVS);
        shader(resident_shader::fxPS,cardPS);shader(resident_shader::fxMarkPS,markPS);shader(resident_shader::fxSettlePS,settlePS);

        const auto target=[](D3D11_BLEND src,D3D11_BLEND dst,D3D11_BLEND_OP alphaOp,D3D11_BLEND_OP op=D3D11_BLEND_OP_ADD){
            D3D11_RENDER_TARGET_BLEND_DESC t{};
            t.BlendEnable=TRUE;t.SrcBlend=src;t.DestBlend=dst;t.BlendOp=op;
            t.SrcBlendAlpha=D3D11_BLEND_ONE;t.DestBlendAlpha=alphaOp==D3D11_BLEND_OP_MAX?D3D11_BLEND_ONE:D3D11_BLEND_INV_SRC_ALPHA;
            t.BlendOpAlpha=alphaOp;t.RenderTargetWriteMask=D3D11_COLOR_WRITE_ENABLE_ALL;
            return t;
        };
        const auto cover=target(D3D11_BLEND_ONE,D3D11_BLEND_INV_SRC_ALPHA,D3D11_BLEND_OP_ADD);
        // Thickness adds up towards one; the alpha channel keeps the latest time.
        const auto soak=target(D3D11_BLEND_INV_DEST_COLOR,D3D11_BLEND_ONE,D3D11_BLEND_OP_MAX);
        const auto most=target(D3D11_BLEND_ONE,D3D11_BLEND_ONE,D3D11_BLEND_OP_MAX,D3D11_BLEND_OP_MAX);
        D3D11_RENDER_TARGET_BLEND_DESC plain{};
        plain.RenderTargetWriteMask=D3D11_COLOR_WRITE_ENABLE_ALL;
        plain.SrcBlend=plain.SrcBlendAlpha=D3D11_BLEND_ONE;plain.DestBlend=plain.DestBlendAlpha=D3D11_BLEND_ZERO;
        plain.BlendOp=plain.BlendOpAlpha=D3D11_BLEND_OP_ADD;
        D3D11_BLEND_DESC b{};
        b.RenderTarget[0]=cover;
        require(device->CreateBlendState(&b,&over),"cover blend");
        b.IndependentBlendEnable=TRUE;
        for(auto& t:b.RenderTarget)t=plain;
        b.RenderTarget[0]=cover;b.RenderTarget[1]=soak;b.RenderTarget[2]=most;
        require(device->CreateBlendState(&b,&stampBlend),"stamp blend");
        // Resting pieces: the pass writes nothing there, so what lies in the film is multiplied by the blend factor.
        auto fade=plain;
        fade.BlendEnable=TRUE;fade.DestBlend=fade.DestBlendAlpha=D3D11_BLEND_BLEND_FACTOR;
        b.RenderTarget[0]=fade;b.RenderTarget[2]=plain;
        require(device->CreateBlendState(&b,&settleBlend),"settle blend");
        // Thickness only: alpha holds the time and must stay.
        auto thin=fade;
        thin.SrcBlend=D3D11_BLEND_ZERO;
        thin.RenderTargetWriteMask=D3D11_COLOR_WRITE_ENABLE_RED|D3D11_COLOR_WRITE_ENABLE_GREEN|D3D11_COLOR_WRITE_ENABLE_BLUE;
        b.RenderTarget[1]=thin;
        require(device->CreateBlendState(&b,&dryBlend),"drying blend");

        D3D11_RASTERIZER_DESC r{};
        r.FillMode=D3D11_FILL_SOLID;r.CullMode=D3D11_CULL_NONE;r.DepthClipEnable=TRUE;
        require(device->CreateRasterizerState(&r,&raster),"raster state");
        D3D11_SAMPLER_DESC s{};
        s.Filter=D3D11_FILTER_MIN_MAG_MIP_LINEAR;s.AddressU=s.AddressV=s.AddressW=D3D11_TEXTURE_ADDRESS_CLAMP;s.MaxLOD=D3D11_FLOAT32_MAX;
        require(device->CreateSamplerState(&s,&linear),"sampler");

        D3D11_BUFFER_DESC c{};
        c.ByteWidth=sizeof(Frame);c.Usage=D3D11_USAGE_DYNAMIC;c.BindFlags=D3D11_BIND_CONSTANT_BUFFER;c.CPUAccessFlags=D3D11_CPU_ACCESS_WRITE;
        require(device->CreateBuffer(&c,nullptr,&constants),"constants");
        D3D11_BUFFER_DESC m{};
        m.ByteWidth=kDecals*kDecalBytes;m.BindFlags=D3D11_BIND_SHADER_RESOURCE|D3D11_BIND_UNORDERED_ACCESS;
        m.MiscFlags=D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;m.StructureByteStride=kDecalBytes;
        require(device->CreateBuffer(&m,nullptr,&decals),"mark list");
        require(device->CreateShaderResourceView(decals.Get(),nullptr,&decalSrv),"mark list view");
        D3D11_UNORDERED_ACCESS_VIEW_DESC u{};
        u.Format=DXGI_FORMAT_UNKNOWN;u.ViewDimension=D3D11_UAV_DIMENSION_BUFFER;
        u.Buffer.NumElements=kDecals;u.Buffer.Flags=D3D11_BUFFER_UAV_FLAG_APPEND;
        require(device->CreateUnorderedAccessView(decals.Get(),&u,&decalUav),"mark list writer");
        constexpr UINT cards[4]{6,0,0,0};
        const D3D11_SUBRESOURCE_DATA start{cards,0,0};
        D3D11_BUFFER_DESC a{};
        a.ByteWidth=sizeof cards;a.Usage=D3D11_USAGE_DEFAULT;a.MiscFlags=D3D11_RESOURCE_MISC_DRAWINDIRECT_ARGS;
        require(device->CreateBuffer(&a,&start,&decalArgs),"mark arguments");

        wchar_t path[32768];
        GetModuleFileNameW(nullptr,path,32768);
        loading=std::async(std::launch::async,&FxLayers::load,Ptr<ID3D11Device>(device),
                           std::filesystem::path(path).parent_path()/L"effects.fxpack");
    }
    // True once the sheets are in; the page-resolution look stays without them.
    bool ready(){
        if(loading.valid()){
            auto got=loading.get();
            problem=got.error;sheets=got.views;loaded=problem.empty();
            if(!loaded)std::fprintf(stderr,"Full-resolution effects off: %s\n",problem.c_str());
        }
        return loaded;
    }

    // The film lies on the room's floor, not under the camera. Floor and camera are room coordinates.
    void place(ID3D11Device* device,ID3D11DeviceContext* ctx,int x,int y,int w,int h,int cameraX,int cameraY,bool clear,float dt){
        clock+=dt;
        const bool fits=placed && x>=floorX && y>=floorY && x+w<=floorX+floorW && y+h<=floorY+floorH;
        if(w<=0 || h<=0){if(clear)placed=used=false;}
        else if(clear || !fits){
            const int fw=std::min(8192,int((float(w)+2*kMarginX)*kFilmScale)),fh=std::min(8192,int((float(h)+kMarginTop+kMarginBottom)*kFilmScale));
            if(fw!=filmW || fh!=filmH || !solids.tex){
                picture(device,fw,fh,DXGI_FORMAT_R16G16B16A16_UNORM,false,solids);   // 8 bits would stall in the slow fade
                picture(device,fw,fh,DXGI_FORMAT_R16G16B16A16_UNORM,false,fluids);
                for(auto& f:fresh)picture(device,fw,fh,DXGI_FORMAT_R16G16_UNORM,false,f);
                filmW=fw;filmH=fh;
            }
            constexpr float none[4]{};
            for(auto* p:{&solids,&fluids,&fresh[0],&fresh[1]})ctx->ClearRenderTargetView(p->rtv.Get(),none);
            floorX=x;floorY=y;floorW=w;floorH=h;
            anchorX=float(x)-kMarginX;anchorY=float(y)-kMarginTop;
            clock=runsUntil=fadedAt=driedAt=0;placed=true;used=false;
        }
        frame.film[0]=float(filmW);frame.film[1]=float(filmH);
        frame.anchor[0]=anchorX-float(cameraX);frame.anchor[1]=anchorY-float(cameraY);
        frame.scale=kFilmScale;frame.clock=clock;
    }
    void forget(){placed=used=live=false;}
    ID3D11UnorderedAccessView* marks() const {return placed?decalUav.Get():nullptr;}

    // Draws this frame's marks into the film. busy: something flew, fell or burst this frame.
    void stamp(ID3D11DeviceContext* ctx,ID3D11Buffer* params,bool busy){
        if(!placed)return;
        if(busy){used=true;runsUntil=clock+kLongestRun;}
        if(!used)return;                      // boots print and tracks smear only once there is blood
        frame.aspect=aspect;frame.lag=0;frame.flags=On;
        upload(ctx);begin(ctx,params,filmW,filmH);
        if(clock<=runsUntil){
            // Blood that has run out to a pixel by now moves from the running film to the lasting one.
            ID3D11ShaderResourceView* running=fresh[freshNow].srv.Get();
            ctx->PSSetShaderResources(50,1,&running);
            ctx->VSSetShader(fullVS.Get(),nullptr,0);ctx->PSSetShader(settlePS.Get(),nullptr,0);
            // Old blood and soot thin out, so a long fight does not end on one red floor. In steps a 16-bit film can hold.
            if(clock-driedAt>=kDryTick){
                const float t=std::min(clock-driedAt,2*kDryTick);driedAt=clock;   // no jump after a quiet spell
                const float blood=std::exp(-t/kBloodThins),keep[4]{blood,blood,std::exp(-t/kSootThins),1};
                ID3D11RenderTargetView* only[]{nullptr,fluids.rtv.Get(),nullptr};
                ctx->OMSetRenderTargets(3,only,nullptr);ctx->OMSetBlendState(dryBlend.Get(),keep,~0u);
                ctx->Draw(3,0);
            }
            const float rest=std::max(clock-fadedAt,0.f),dim=std::exp(-rest/kLitterDark);fadedAt=clock;
            const float keep[4]{dim,dim,dim,std::exp(-rest/kLitterGone)};
            ID3D11RenderTargetView* settle[]{solids.rtv.Get(),fluids.rtv.Get(),fresh[freshNow^1].rtv.Get()};
            ctx->OMSetRenderTargets(3,settle,nullptr);ctx->OMSetBlendState(settleBlend.Get(),keep,~0u);
            ctx->Draw(3,0);
            running=nullptr;ctx->PSSetShaderResources(50,1,&running);
            ctx->OMSetRenderTargets(0,nullptr,nullptr);
            freshNow^=1;
        }
        ctx->CopyStructureCount(decalArgs.Get(),4,decalUav.Get());
        ID3D11RenderTargetView* film[]{solids.rtv.Get(),fluids.rtv.Get(),fresh[freshNow].rtv.Get()};
        ctx->OMSetRenderTargets(3,film,nullptr);ctx->OMSetBlendState(stampBlend.Get(),nullptr,~0u);
        auto list=decalSrv.Get();ctx->VSSetShaderResources(49,1,&list);
        ctx->VSSetShader(markVS.Get(),nullptr,0);ctx->PSSetShader(markPS.Get(),nullptr,0);
        ctx->DrawInstancedIndirect(decalArgs.Get(),0);
        end(ctx);
    }

    // Draws what flies and burns at the moment shown: lag seconds before the newest simulated frame.
    void render(ID3D11Device* device,ID3D11DeviceContext* ctx,ID3D11Buffer* params,ID3D11ShaderResourceView* pool,
                ID3D11ShaderResourceView* roomLight,ID3D11ShaderResourceView* page,int pageW,int pageH,int shownW,int shownH,bool flying,float lag,uint64_t number,
                double seconds,bool calm,bool still){
        aspect=std::clamp(float(shownH)*float(pageW)/(float(pageH)*float(std::max(shownW,1))),.8f,1.6f);
        frame.aspect=aspect;frame.lag=std::max(lag,0.f);
        live=flying;
        frame.flags=On|(used?FilmUsed:0u)|(live?Airborne:0u)|(calm?Calm:0u)|(still?Still:0u);
        frame.time=float(std::fmod(seconds,4096.)-double(frame.lag));
        const int scale=shownH>1700?6:shownH>1250?5:4;
        const int w=pageW*scale,h=pageH*scale;
        frame.layer[0]=float(w);frame.layer[1]=float(h);
        frame.pass=frame.first=0;
        if(live){
            D3D11_TEXTURE2D_DESC have{};
            if(layers[0].tex)layers[0].tex->GetDesc(&have);
            if(have.Width!=UINT(w) || have.Height!=UINT(h)){
                for(auto& l:layers)picture(device,w,h,DXGI_FORMAT_R16G16B16A16_FLOAT,true,l);
                drawnFrame=~uint64_t(0);
            }
        }
        if(live && (number!=drawnFrame || frame.lag!=drawnLag)){
            begin(ctx,params,w,h);
            ID3D11ShaderResourceView* state[]{pool};ctx->VSSetShaderResources(3,1,state);
            ID3D11ShaderResourceView* room[]{roomLight};ctx->VSSetShaderResources(29,1,room);
            ctx->PSSetShaderResources(5,1,&page);                      // the front wall hides what is behind it
            ctx->VSSetShader(cardVS.Get(),nullptr,0);ctx->PSSetShader(cardPS.Get(),nullptr,0);
            ctx->OMSetBlendState(over.Get(),nullptr,~0u);
            const auto draw=[&](unsigned pass,unsigned first,unsigned count){
                frame.pass=pass;frame.first=first;upload(ctx);
                ctx->DrawInstanced(6,count,0,0);
            };
            constexpr float none[4]{};
            unbindFire(ctx);
            for(int i=0;i<3;++i){
                ctx->ClearRenderTargetView(layers[i].rtv.Get(),none);
                auto rtv=layers[i].rtv.Get();ctx->OMSetRenderTargets(1,&rtv,nullptr);
                // Fire first, then gore: what is blown out of a blast flies in front of it.
                if(i==0){draw(0,0,kFireFirst);draw(1,kFireFirst,kPoolSlots-kFireFirst);draw(1,0,kFireFirst);}
                // Over the figures, fire and smoke have a layer of their own: the picture thins them over a figure.
                else if(i==1){draw(2,kGoreFirst,kPoolSlots-kGoreFirst);draw(2,0,kFireFirst);}
                else draw(2,kFireFirst,kGoreFirst-kFireFirst);
            }
            page=nullptr;ctx->PSSetShaderResources(5,1,&page);
            end(ctx);
            for(auto& l:layers)ctx->GenerateMips(l.srv.Get());
            drawnFrame=number;drawnLag=frame.lag;
        }
        upload(ctx);
    }
    // Layers, film and constants for the final picture (resident_display.hlsl).
    void bind(ID3D11DeviceContext* ctx,ID3D11ShaderResourceView* light){
        ID3D11ShaderResourceView* views[]{live?layers[0].srv.Get():nullptr,live?layers[1].srv.Get():nullptr,
            used?solids.srv.Get():nullptr,used?fluids.srv.Get():nullptr,used?fresh[freshNow].srv.Get():nullptr,light};
        ctx->PSSetShaderResources(24,6,views);
        auto fire=live?layers[2].srv.Get():nullptr;ctx->PSSetShaderResources(35,1,&fire);
        auto cb=constants.Get();ctx->PSSetConstantBuffers(9,1,&cb);
    }
    static void unbindFire(ID3D11DeviceContext* ctx){ID3D11ShaderResourceView* none=nullptr;ctx->PSSetShaderResources(35,1,&none);}
    static void unbind(ID3D11DeviceContext* ctx){
        unbindFire(ctx);
        ID3D11Buffer* none=nullptr;ctx->PSSetConstantBuffers(9,1,&none);
    }
};
} // namespace stv::host
