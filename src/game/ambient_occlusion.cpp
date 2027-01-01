// Ambient occlusion goes in before the alpha list: the world, the first person models and the characters are in the
// depth buffer, and leaves, glass, particles, shadows, decals, the bloom and the HUD land on top.
#include <cmath>
#include "common/options.h"
#include "game/coop.h"
#include "game/gun.h"
#include "game/layout.h"
#include "d3d/occlusion.h"
#include "xdk/hle.h"

using namespace kernel;
void CoopLife(X86Context ctx,coop::Pose& pose);
bool SpawnPoint(X86Context ctx,coop::Pose& anchor,float dx,float dz,bool opening);

namespace {

constexpr uint32_t kTransforms = 0x27BFF8;  // the renderer's transform cache: 64 byte matrices by type from +0xC60
constexpr uint32_t kViewTransform = 0xC60;  // type 0, set by the camera begin update 0x2B830
constexpr uint32_t kProjection = 0x297720;  // camera to screen, written only by the camera begin update 0x2B830

}  // namespace

// before the frame's call that sorts and draws list 2, the alpha blended meshes
void AmbientOcclusion(X86Context& ctx, uint8_t*) {
    if (coop::enabled() && R32(layout::kWorld) && R32(kTransforms)) {
        uint32_t player = R32(layout::kWorld) + layout::kWorldPlayer;
        coop::Pose pose{};
        for (unsigned i = 0; i < 3; ++i) {
            pose.eye[i] = G<float>(player + 0x100 + 4*i);
            pose.aim[i] = G<float>(player + 0xF0 + 4*i);
        }
        static uint32_t lastWorld=0;
        static float previous=0;
        static bool placed=false;
        float time=G<float>(R32(layout::kWorld)+layout::kTimerTime);
        if(lastWorld!=player || time+.5f<previous) {placed=false;lastWorld=player;}
        previous=time;
        float x,z;
        if(coop::pendingJoin().mission || coop::seat()==1) placed=true;
        if(!placed && R32(R32(layout::kWorld)+0x5ae0)==28 &&
           coop::offset(coop::seat(),pose.aim,x,z)) {
            auto candidate=pose;
            if(SpawnPoint(ctx,candidate,x,z,true)) {
                for(unsigned i=0;i<3;i++) {
                    float delta=candidate.eye[i]-pose.eye[i];
                    for(uint32_t field:{0x20u,0xA0u,0x100u,0x190u,0x210u,0x220u,0x230u})
                        G<float>(player+field+4*i)+=delta;
                    pose.eye[i]=candidate.eye[i];
                }
            }
            // The native mission start is the fallback when no offset fits.
            placed=true;
        }
        // Isolated pad test only. Move the actual camera/player once per test waypoint.
        if(std::getenv("BLACK_TEST_PAD") && std::getenv("BLACK_TEST_STREET")) {
            static unsigned tick=0,previousId=0;
            const char* path=std::getenv("BLACK_TEST_WAYPOINT");
            if(++tick%10==0) if(auto file=std::fopen(path?path:"street.txt","r")) {
                unsigned id; float target[3];
                if(std::fscanf(file,"%u %f %f %f",&id,target,target+1,target+2)==4 && id!=previousId) {
                    previousId=id;
                    float health;
                    if(std::fscanf(file,"%f",&health)==1 && health>0 && health<=1200)
                        G<float>(player+0x2f0)=health;
                    unsigned packs;
                    if(std::fscanf(file,"%u",&packs)==1 && packs<=3)
                        G<uint8_t>(player+0x8e1)=uint8_t(packs);
                    for(int i=0;i<3;i++) {
                        float d=target[i]-pose.eye[i];
                        for(uint32_t field:{0x20u,0xA0u,0x100u,0x190u,0x210u,0x220u,0x230u})
                            G<float>(player+field+4*i)+=d;
                        pose.eye[i]+=d;
                    }
                }
                std::fclose(file);
            }
        }
        pose.trigger = R32(player + 0x32C) != 0;
        if(G<uint8_t>(player+0x3a1)) pose.trigger|=coop::Crouch;
        float drop=1.45f-(pose.eye[1]-G<float>(player+0xa4));
        if(drop>0 && drop<.6f) pose.trigger|=uint32_t(drop*1000.f+.5f)<<4;
        coop::Stance{lean::Amount(), sprint::CarryAmount(), sights::Raised()}.write(pose);
        CoopLife(ctx,pose);
        coop::update(pose, &G<float>(R32(kTransforms) + kViewTransform), &G<float>(kProjection));
    }
    uint32_t mode = game::Opt().ambient_occlusion;
    if (mode) d3d::Occlusion(&G<float>(kProjection), mode == 2);
}
