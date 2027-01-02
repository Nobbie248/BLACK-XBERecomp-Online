#include "../src/game/coop.cpp"
#include <cassert>
#include <cstdio>
#include <thread>
using namespace coop;
int main(int argc, char **argv) {
    // Run four processes with "transfer <original seat> <chosen seat>".
    if(argc==4 && !std::strcmp(argv[1],"transfer")){
        int me=std::atoi(argv[2]),target=std::atoi(argv[3]);
        _putenv_s("BLACK_TEST_PAD","transfer");
        assert(begin(me==1,htonl(INADDR_LOOPBACK),92341,me==1?2:me));
        if(me==1) toggleMovement(Lean);
        progress={12345,7,11};areaId=1;needHostMap=false;
        Pose pose{{float(me),2,3},{0,0,1},0};
        pose.equipped=session<<8;
        auto start=Clock::now();
        bool sent=false;
        while(Clock::now()-start<std::chrono::seconds(9)){
            auto now=Clock::now();
            pump(pose,now);
            if(me==1 && !sent && now-start>std::chrono::seconds(2)){
                assert(board.mask==15);
                assert(moderationCommand(target==2?"/host p2":target==3?"/HOST P3":"/host p4"));
                assert(transfer.target==unsigned(target));
                sent=true;
            }
            Sleep(5);
        }
        auto expected=me==1?target:me==target?1:me;
        assert(slot==expected && progress.attempt==7);
        assert(movementRules()==Lean);
        if(expected==1){
            assert(board.mask==15);
            for(int i=2;i<=4;i++)assert(links[i-2]->active(Clock::now()) &&
                links[i-2]->remote.eye[0]==(i==target?1:i));
        }else assert(links[0]->active(Clock::now()) && links[0]->remote.eye[0]==target);
        printf("PASS P%d now P%d after /host p%d\n",me,expected,target);
        return 0;
    }
    if(argc==4 && !std::strcmp(argv[1],"transition")) {
        bool primary=!std::strcmp(argv[2],"host");
        bool saving=!std::strcmp(argv[3],"save");
        _putenv_s("BLACK_TEST_PAD","transition");
        assert(begin(primary,htonl(INADDR_LOOPBACK),92341));
        assert(!silverWeapons());
        toggleSilverWeapons();
        assert(silverWeapons()==primary);
        changeDifficulty(-1);
        assert(difficulty()==(primary?0u:1u));
        changeDifficulty(-1);
        assert(difficulty()==(primary?AgainstAllOdds:1u));
        assert(!movementRules());
        toggleMovement(Ads);toggleMovement(Sprint);
        assert(movementRules()==(primary?unsigned(Ads|Sprint):0u));
        if(!std::strcmp(argv[3],"props")){
            auto& link=*links[0];
            link.testProxy=true; // EOS packet size, encoding and send rate
            progress={12345,7,11};
            Pose pose{{1,2,3},{0,0,1},primary};
            pose.equipped=session<<8;
            Blast old{};
            old.kind=1; old.objectTrigger=1; old.pos[0]=-35.9f; old.radius=10; old.damage=1000;
            if(primary){
                // Drop the first page, deliver the second twice, then retry.
                for(unsigned i=0;i<120;i++) recordBreak({10000+i,0,0});
                breaks::Cursor tx{},rx{};
                breaks::Page first{},second{};
                auto now=Clock::now();
                auto bytes=tx.write(first,true,session,1,now);
                auto tail=tx.write(second,true,session,1,now);
                assert(bytes && tail && second.offset==112);
                breaks::reset();
                rx.read(second,tail,false,session);
                rx.read(second,tail,false,session);
                assert(!rx.received && breaks::history.all.size()==8);
                rx.read(first,bytes,false,session);
                assert(rx.received==120 && breaks::history.all.size()==120);
                assert(!tx.write(first,true,session,1,now));
                assert(tx.write(first,true,session,1,now+std::chrono::seconds(1)) && !first.offset);
                auto ack=rx.write(second,false,session,1,now);
                assert(ack==breaks::Header);
                tx.read(second,ack,true,session);
                assert(tx.acked==120 && !tx.write(first,true,session,1,now+std::chrono::seconds(2)));
                breaks::reset();
                for(unsigned i=1;i<=300;i++) recordWave({i,1000+i,1,0});
                recordWave({301,1301,2,3});
                recordWave({302,1302,4,0xffffffffu});
                recordWave({301,1301,1,4}); // older report cannot rewind a wave
                for(unsigned i=1;i<=1024;i++) damageProp({i,i%12,0,i%7,1+i%2});
                damageProp({1025,0xffffffff,0,0,3});
                damageProp({1026,0xffffffff,0,0,4});
                damageProp({1027,0x8000,0,0,6});
                reportBlast(old);
                for(unsigned i=0;i<5000;i++) recordBreak({10000+i,0,0});
                for(unsigned i=0;i<160;i++) recordBreak({20000+i/32,uint16_t(i%32),uint8_t(i%32)});
            }else {
                Sleep(450);
                recordBreak({30000,1234,6,false});
            }
            auto started=Clock::now();
            while(Clock::now()-started<std::chrono::seconds(10)){
                link.tick(pose,Clock::now());
                if(primary && link.live && worldProps.count==1028) damageProp({1028,0x8000,0,0,6});
                if(!primary && worldProps.count==1029 && link.waveCursor.received==302 && breaks::history.all.size()==5161) break;
                Sleep(2);
            }
            assert(link.live && worldProps.count==1029);
            assert(silverWeapons());
            assert(movementRules()==(Ads|Sprint) && difficulty()==AgainstAllOdds);
            assert(priorTrigger(old)==!primary);
            if(!primary) for(auto b:link.receivedBlasts.events) assert(!b.id);
            old.pos[0]+=2;
            assert(!priorTrigger(old));
            assert(breaks::history.all.size()==5161);
            for(auto b:breaks::history.all){
                if(b.key==30000) assert(!b.remove && b.stage==1234 && b.part==6);
                else if(b.key>=20000) assert(b.key<20005 && b.stage==b.part && b.part<32);
                else assert(b.key>=10000 && b.key<15000 && !b.stage && !b.part);
            }
            for(unsigned i=1;i<=300;i++){
                auto w=waveProgress(i,1000+i);
                assert(w.next==1 && w.remaining==0);
            }
            assert(waveProgress(301,1301).next==2 && waveProgress(301,1301).remaining==3);
            assert(waveProgress(302,1302).remaining==0xffffffffu);
            if(!primary){
                requestEncounter({1,1001,0});
                for(auto e:encounters.entries) assert(e.node!=1);
                requestEncounter({301,1301,2});
                bool requested=false;
                for(auto e:encounters.entries) requested|=e.node==301 && e.wave==2;
                assert(requested);
                puts("PASS late join keeps 300 spent nodes, later waves and unlimited spawners");
            }
            bool seen[1029]{};
            for(unsigned i=0;i<worldProps.count;i++){
                auto& r=worldProps.items[i];
                if(r.transition==7) continue;
                if(r.transition==6) assert(r.historical()==(!primary && r.key==1027));
                assert(r.key && r.key<=1028 && !seen[r.key]);
                seen[r.key]=true;
                if(r.key<=1024) assert(r.transition==1+r.key%2 && r.stage==r.key%7 && r.part==r.key%12);
                else assert(r.transition==(r.key==1025?3:r.key==1026?4:6));
            }
            puts("PASS spent blast suppressed and live effect retained on same journal page");
            printf("PASS %s late join 1027 destruction records in %lld ms\n",argv[2],
                (long long)std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now()-started).count());
            resetPickups();
            assert(!waveProgress(1,1001).next && !waveProgress(301,1301).next);
            leave();
            return 0;
        }
        auto start=Clock::now();
        if(primary){
            progress={12345,7,11};
            choice=1;
            beginResults(1,true); // Treneska -> Naszran Town (internal ID 5)
            assert(missionChoice()==2);
        }
        bool mapOpen=false,ready=false,launched=false;
        while(Clock::now()-start<std::chrono::seconds(10)){
            auto age=Clock::now()-start;
            poll();
            if(primary){
                if(saving && age<std::chrono::milliseconds(1200)){
                    nextLobby(false,false,2,false);
                }else{
                    auto state=nextLobby(true,ready,2,false);
                    ready=state==StartState::Ready;
                    if(!participants)ready=false;
                    if(state==StartState::Launch){launched=true;break;}
                }
            }else if(!mapOpen){
                auto state=titleLobby(true,false);
                if(state==StartState::Launch){
                    assert(missionChoice()==2 && !progress.level && !pendingJoin().mission);
                    if(saving) assert((links[0]->campaign.next&255)==Between);
                    assert(!prepareMissionLoad());
                    mapOpen=true;
                }
            }else{
                assert(!progress.level);
                if(nextLobby(true,false,2,true)==StartState::Launch){
                    assert(prepareMissionLoad() && pendingJoin().mission==6);
                    launched=true;
                    // Continue sending acknowledgements through simulated loss.
                    for(int i=0;i<80;i++){poll();Sleep(10);}
                    break;
                }
            }
            Sleep(10);
        }
        assert(launched);
        assert(silverWeapons());
        assert(movementRules()==(Ads|Sprint) && difficulty()==AgainstAllOdds);
        printf("PASS transition %s %s on Naszran Town\n",argv[2],argv[3]);
        leave();
        return 0;
    }
    bool host = argc == 2;
    Link l(htonl(INADDR_LOOPBACK), host ? 42910 : 42911, host ? 42911 : 42910, 123);
    assert(l.sock != INVALID_SOCKET);
    Pose sample{{host ? 1.f : 2.f, 0, 0}, {0, 0, 1}, host};
    sample.shots = host ? 3 : 7;
    sample.magazine = host ? 12 : 8;
    if (argc == 3) {
        {
            static PropHistory h{};
            PropState pose{42,TransformPart,0,1,SettledProp,{4,1,2},{0,0,0},1};
            rememberProp(h,pose);
            rememberProp(h,{42,0xffffffff,0,0,4});
            rememberProp(h,{42,0,0,0,2});
            auto newer=pose;
            newer.point[0]=7;
            newer.stage=2;
            rememberProp(h,newer);
            rememberProp(h,pose);
            newer.stage=3;
            newer.force=7;
            rememberProp(h,newer);
            assert(h.count==3 && h.items[0].point[0]==7 && h.items[0].stage==2);
            rememberProp(h,{42,0x20002,0,0,ScriptProp});
            rememberProp(h,{42,0x20002,0,0,ScriptProp});
            rememberProp(h,{42,0x20004,0,0,ScriptProp});
            rememberProp(h,{42,0x20000,0,0,ScriptProp});
            assert(h.count==5 && h.items[4].part==0x20004);
            puts("PASS barrier activation and damage unlock coexist without script blast replay");
            puts("PASS settled transforms coexist with impacts and destruction, rejecting stale or invalid poses");
        }
        {
            CachedBones idle{};
            Skeleton first{42,1},second{42,1};
            first.matrix[0][0]=second.matrix[0][1]=4096;
            second.matrix[0][9]=1000;
            auto at=Clock::now();
            idle.receive(first,4,at,true);
            at+=std::chrono::milliseconds(150);
            idle.receive(second,12,at,true);
            idle.receive(first,5,at+std::chrono::milliseconds(20),true);
            auto mid=idle.sample(at+std::chrono::milliseconds(66));
            assert(mid.matrix[0][9]>480 && mid.matrix[0][9]<510);
            assert(std::abs(std::hypot(mid.matrix[0][0],mid.matrix[0][1])-4096)<2);
            assert(idle.sample(at+std::chrono::milliseconds(150)).matrix[0][9]==1000);
            first.key=56;
            idle.receive(first,13,at+std::chrono::milliseconds(160),true);
            assert(!idle.blendMs && idle.pose.key==56);
            puts("PASS idle skeleton interpolation, reordered frame and actor replacement");
        }
        {
            Gait g;
            auto now=Clock::now();
            Enemy e{42,{1,0,1},100};
            Performance clip{42,0,0,"SH_AR_S_001",""};
            Motion m{42};m.stance=blendState(1,0);
            g.observe(e,now);
            now+=std::chrono::seconds(1);
            assert(g.stationary(clip,m,now));
            m.speed=2;
            assert(!g.stationary(clip,m,now));
            m.speed=0;m.stance=blendState(1,1.4f);
            assert(!g.stationary(clip,m,now));
            m.stance=blendState(1,0);
            std::strcpy(clip.lower,"SH_AR_S_MOV");
            assert(!g.stationary(clip,m,now));
            std::strcpy(clip.lower,"SH_AR_S_001");
            for(int i=0;i<4;i++){e.feet[0]+=.003f;g.observe(e,now);}
            assert(!g.stationary(clip,m,now));
            assert(g.stationary(clip,m,now+std::chrono::seconds(1)));
            puts("PASS moving feet, movement clips and speed require authoritative poses");
        }
        assert(blendState(1,0.f)==(LocalBlend|1u));
        assert(blendState(1,2.125f)==(LocalBlend|(2125u<<8)|1u));
        assert(blendState(0,30.f)==(LocalBlend|(30000u<<8)));
        assert(blendState(1,NAN)==1 && blendState(0,-1.f)==0 && blendState(1,31.f)==1);
        puts("PASS locomotion speed, stance preservation and invalid input fallback");
        assert(healthSegments(1.f)==22 && healthSegments(.5f)==6);
        assert(healthSegments(668.f/1200.f)==7);
        assert(healthSegments(0)==0 && healthSegments(NAN)==0);
        assert(healthSegments(.42f)==4 && criticalHealth(4));
        assert(healthSegments(.43f)==5 && !criticalHealth(5));
        for(int maxHp:{750,1200}) for(int hp=1;hp<=maxHp;hp++) {
            float ratio=float(hp)/maxHp;
            unsigned bars=healthSegments(ratio);
            assert(bars>=1 && bars<=22 && criticalHealth(bars)==(bars<=4));
        }
        puts("PASS native squared health scale and four-segment red threshold");
        {
            float eye[]={0,1.45f,0};
            unsigned rays=0;
            auto blocked=[&](float distance,bool visible) {
                float feet[]={distance,0,0};
                return blocksRespawn(feet,eye,[&](const float* from,const float* to) {
                    ++rays;
                    assert(from[0]==distance && from[1]==1.45f && to==eye);
                    return visible;
                });
            };
            assert(blocked(10,false) && blocked(3,true) && !blocked(50.01f,true));
            assert(rays==0);
            assert(!blocked(10.01f,false) && blocked(10.01f,true));
            assert(!blocked(50,false) && blocked(50,true) && rays==4);
            puts("PASS respawn proximity, cover and sight at 10 and 50 metres");
        }
        for(unsigned native:{1u,19u,1u}){
            setPackLayout(native);
            auto layout=packLayout();
            struct TestPad {uint16_t buttons{};uint8_t analog[8]{};} pad;
            const bool y=native==19;
            assert(layout.keyboardButton(9)==(y?3:9));
            assert(layout.keyboardButton(3)==(y?8:3));
            assert(layout.keyboardButton(8)==(y?9:8));
            auto press=[&]{if(y)pad.analog[3]=255;else pad.buttons|=2;};
            PackButton action;
            press();
            assert(layout.read(pad,false));
            assert(action.poll(layout.read(pad,true),true,0)==PackAction::Holding);
            assert(action.poll(layout.read(pad,true),true,100)==PackAction::Self);
            press();
            assert(action.poll(layout.read(pad,true),true,200)==PackAction::Holding);
            press();
            assert(action.poll(layout.read(pad,true),true,700)==PackAction::Give);
            assert(action.poll(layout.read(pad,true),true,710)==PackAction::Spent);
            if(y)pad.buttons=2;else pad.analog[3]=255;
            assert(!layout.read(pad,true));
            assert(y?pad.buttons==2:pad.analog[3]==255);
        }
        puts("PASS remapped health pack tap, hold, release and unrelated controls");
        PackButton pack;
        assert(pack.poll(true,true,0)==PackAction::Holding);
        assert(pack.poll(false,true,499)==PackAction::Self);
        assert(pack.poll(true,true,600)==PackAction::Holding);
        assert(pack.poll(true,true,1100)==PackAction::Give);
        assert(pack.poll(true,true,1600)==PackAction::Spent);
        assert(pack.poll(false,true,1601)==PackAction::Spent);
        assert(pack.poll(true,true,1700)==PackAction::Holding);
        assert(pack.poll(true,false,1900)==PackAction::Idle);
        assert(pack.poll(false,true,2100)==PackAction::Spent);
        assert(cleanName("roman%<>")=="ROMAN");
        assert(cleanName("ABCD1234EFGHmore")=="ABCD1234EFGH");
        assert(label(2)=="P2");
        std::puts("PASS tap, hold, release, cancellation and name validation");
        for(float speed:{60,25,1000,30,60,60,1000,1000,30,30,100,70,60,25,60,1000,60,20})
            assert(validRoundSpeed(speed));
        assert(!validRoundSpeed(0) && !validRoundSpeed(1001) && !validRoundSpeed(NAN));
        static PropHistory cache{};
        rememberProp(cache,{123,0xffffffff,0,0,3});
        rememberProp(cache,{123,0xffffffff,0,0,4});
        rememberProp(cache,{123,0xffffffff,0,0,5});
        assert(cache.count==2 && cache.items[1].transition==5);
        {
            Packet dense{}, parts[2]{};
            int size[2]{},count=0;
            std::memset(&dense,0x55,sizeof(dense));
            encode(&dense,sizeof(dense),42,[&](const void* p,unsigned n){
                assert(count<2 && n<=DatagramLimit);
                std::memcpy(&parts[count],p,n);
                size[count++]=n;
            });
            assert(count==2);
            FrameReader decoder;
            assert(!decoder.receive(parts[0],size[0],false));
            assert(!decoder.receive(parts[1],size[1]-1,true));
            assert(!decoder.receive(parts[1],size[1],true));
            assert(!decoder.receive(parts[1],size[1],true));
            assert(decoder.receive(parts[0],size[0],true)==sizeof(Packet));
            assert(!std::memcmp(parts,&dense,sizeof(Packet)));
            puts("PASS dense snapshot, reordered halves, duplicates and truncation");
            Packet eosParts[3]{};
            int sizes[3]{}, fragments=0;
            encode<EosLimit>(&dense,sizeof(dense),43,[&](const void* data,unsigned n){
                assert(n<=1170 && fragments<3);
                std::memcpy(&eosParts[fragments],data,n);
                sizes[fragments++]=n;
            });
            PacketReader<EosLimit> eos;
            assert(fragments==3);
            for(int i:{2,2,0}) assert(!eos.receive(eosParts[i],sizes[i],true));
            assert(eos.receive(eosParts[1],sizes[1],true)==sizeof(Packet));
            assert(!std::memcmp(&dense,&eosParts[1],sizeof(Packet)));
            puts("PASS EOS 1170 byte cap and reordered three-part snapshots");
            CampaignPacket brief{0x454b4c42,77,81,0,{},0x10f};
            brief.items[0]=73;
            encode<EosLimit>(&brief,sizeof(brief),44,[&](const void* data,unsigned n){
                assert(n<100);
                Packet frame{};std::memcpy(&frame,data,n);
                assert(eos.receive(frame,n,true)==sizeof(brief));
                assert(!std::memcmp(&frame,&brief,sizeof(brief)));
            },true);
            puts("PASS compact EOS briefing with launch ticket");
            TeamHits confirmed[4]{}, applied[4]{};
            for(unsigned seq:{1u,3u,3u,2u}){
                for(unsigned i=1;i<4;++i) confirmed[i]={100+i,seq*i*256};
                enemyVictims(14,confirmed);
                FightPacket msg{0x374b4c42,77,seq,fight};
                bool delivered=false;
                encode<EosLimit>(&msg,sizeof(msg),50+seq,[&](const void* data,unsigned n){
                    Packet frame{};std::memcpy(&frame,data,n);
                    if(eos.receive(frame,n,true)!=sizeof(msg)) return;
                    FightPacket received{};
                    std::memcpy(&received,&frame,sizeof(received));
                    assert(!received.data.covers(1,100));
                    for(unsigned i=1;i<4;++i){
                        auto& f=received.data;
                        assert(f.covers(i+1,100+i) && !f.covers(i+1,200+i));
                        unsigned before=applied[i].total;
                        auto delta=applied[i].accept(f.impacts[i],100+i);
                        assert(delta==(seq*i*256>before?seq*i*256-before:0));
                    }
                    delivered=true;
                },true);
                assert(delivered);
            }
            fight={};
            puts("PASS EOS P2-P4 enemy damage, missing update, duplicate, reordering and respawn");
        }
        {
            // P2 sends the same blast again after P3 connects. P4 was
            // already present and must still receive the retry.
            auto now=Clock::now();
            for(auto& link:links){
                assert(!link);
                link=std::make_unique<Link>();
                link->live=true; link->last=now;
            }
            links[1]->live=false;
            BlastPacket page{};
            page.data.events[1].id=1;
            auto relay=[&]{
                Packet p{};
                std::memcpy(&p,&page,sizeof(page));
                links[0]->forward(p,sizeof(page),now);
            };
            relay();
            now+=std::chrono::milliseconds(100);
            links[1]->live=true; links[1]->joinedAt=now;
            relay();
            assert(links[1]->serial==0 && links[2]->serial==2);
            page.data.events[2].id=2;
            relay();
            assert(links[1]->serial==1 && links[2]->serial==3);
            for(auto& link:links) link.reset();
            puts("PASS P2 explosion retry skipped for late P3, retained for P4");
        }
        {
            // Isolate the audit channel from normal rotating pages. Simulate
            // two inventories by swapping the process-local journals at each end.
            Link server(htonl(INADDR_LOOPBACK),44860,44861,53), client(htonl(INADDR_LOOPBACK),44861,44860,53);
            auto at=Clock::now();
            for(auto link:{&server,&client}) {
                link->live=true; link->last=at;
                link->next=link->nextCampaign=link->heartbeat=at+std::chrono::seconds(30);
                link->area=501; link->assigned=1;
            }
            server.peerSeat=2; server.remote.equipped=72<<8; client.remote.equipped=71<<8;
            progress={5,2,1}; session=72; slot=2; owner=1; areaId=501; useAlly(true);
            audit::reset();
            worldProps.count=0; collectedItems.clear();
            rememberPickup(900,false);
            rememberProp(worldProps,{37,1,80,0,0});
            audit::living[0]=200; audit::living[1]=201;
            auto before=audit::digest();
            client.syncWorld(at);
            slot=1; session=71;
            for(unsigned i=200;i<231;++i) if(i!=201) reportDeath({i});
            for(auto& d:fight.dead) assert(d.key!=200);
            audit::record(502,201);
            for(unsigned i=1;i<=150;++i) rememberPickup(i,false);
            for(unsigned i=1;i<=40;++i) rememberProp(worldProps,{i,1,0,0,1});
            progress.goals[0]={1,2};
            auto expected=audit::digest();
            Sleep(12);
            server.tick(sample,at);
            assert(server.repairs.pending && server.nextCampaign==Clock::time_point{});
            assert(server.repairs.deaths[0]==200 && !server.repairs.deaths[1]);
            assert(server.repairs.props && server.repairs.pickups);
            for(int i=0;server.repairs.pending;++i) {
                assert(i<5);
                server.syncWorld(at);
            }
            slot=2; session=72; audit::reset(); worldProps.count=0;
            collectedItems.clear(); rememberPickup(900,false);
            rememberProp(worldProps,{37,1,80,0,0});
            Sleep(12); client.tick(sample,at);
            uint32_t live[EnemyCount]={200,201};
            checkLiving(live);
            assert(live[0]==200 && !live[1]);
            auto after=audit::digest();
            assert(worldProps.count==40 && collectedItems.size()==151);
            assert(!std::memcmp(&after,&expected,sizeof(after)));
            audit::ReportPacket same{};
            same.digest=after;
            audit::Queue q{};
            q.compare(same);
            assert(!q.pending);
            audit::RepairPacket bad{};
            bad.h=server.repairs.h; bad.pickups[0]=999;
            auto deliver=[&]() {
                Packet wire{};
                std::memcpy(&wire,&bad,sizeof(bad));
                client.receiveAudit(wire,sizeof(bad),at);
            };
            ++bad.h.attempt; deliver(); --bad.h.attempt;
            ++bad.h.host; deliver(); --bad.h.host;
            ++bad.h.guest; deliver(); --bad.h.guest;
            ++bad.h.room; deliver(); --bad.h.room;
            assert(!collectedItems.count(999));
            bad.props[0]={37,1,75,0,0};
            deliver(); deliver();
            assert(collectedItems.count(999) && worldProps.count==40 && worldProps.items[0].health==0);
            // Repeated checks following loss must still request missing data.
            same.digest=before;
            q.compare(same);
            audit::RepairPacket dropped{};
            assert(q.take(dropped));
            q.compare(same);
            audit::RepairPacket retry{};
            assert(q.take(retry) && !std::memcmp(&retry,&dropped,sizeof(retry)));
            // A new area controller may only report deaths for its grant.
            slot=1; session=71;
            audit::ReportPacket delegated{};
            delegated.h={audit::Report,53,2,5,2,71,72,501,2};
            delegated.deaths[0]=333;
            delegated.digest=audit::digest();
            Packet wire{};
            std::memcpy(&wire,&delegated,sizeof(delegated));
            at+=std::chrono::milliseconds(1200);
            server.last=at;
            server.receiveAudit(wire,sizeof(delegated),at);
            assert(!audit::confirmed.count(audit::identity(501,333)));
            server.assigned=2;
            server.receiveAudit(wire,sizeof(delegated),at);
            assert(audit::confirmed.count(audit::identity(501,333)));
            for(unsigned seat:{3u,4u}) {
                server.peerSeat=seat;
                server.remote.equipped=(70+seat)<<8;
                audit::ReportPacket peer{};
                peer.h={audit::Report,53,1,5,2,71,70+seat,501,2};
                peer.digest=audit::digest();
                peer.living[0]=333;
                peer.deaths[0]=444;
                std::memcpy(&wire,&peer,sizeof(peer));
                server.clearStats();
                server.receiveAudit(wire,sizeof(peer),at);
                assert(server.repairs.pending && server.repairs.deaths[0]==333);
                assert(!audit::confirmed.count(audit::identity(501,444)));
            }
            resetPickups(); useAlly(false); session=0; slot=0;
            puts("PASS delegated death authority and independent P3/P4 repair checks");
            assert(audit::confirmed.empty() && !audit::living[0]);
            puts("PASS UDP world audit, multi-page repair, expired death, retries and stale session rejection");
        }
        {
            progress={5,2,1};
            backup.team.host=71;
            backup.team.level=5;
            backup.team.attempt=2;
            for(unsigned i=0;i<4;++i) {
                auto& p=backup.pages[i];
                p.host=i==2?99:71;
                p.level=i==3?6:5;
                p.attempt=i==1?1:2;
                p.area=501+i;
                p.dead[0]=700+i;
            }
            slot=2;
            restoreStandbyDeaths(backup);
            assert(audit::confirmed.empty());
            slot=1;
            restoreStandbyDeaths(backup);
            assert(audit::confirmed.size()==1 && audit::confirmed.count(audit::identity(501,700)));
            audit::ReportPacket blank{};
            blank.h.area=501;
            blank.living[0]=700;
            for(unsigned i=1;i<=PropCount;++i) rememberProp(worldProps,{i,1,0,0,1});
            for(unsigned i=1;i<=512;++i) rememberPickup(i,false);
            auto expected=audit::digest();
            audit::Queue q{};
            q.compare(blank);
            std::vector<audit::RepairPacket> pages;
            while(q.pending) {
                assert(pages.size()<400);
                pages.emplace_back();
                assert(q.take(pages.back()));
            }
            assert(pages.front().deaths[0]==700);
            worldProps.count=0;
            collectedItems.clear();
            for(auto it=pages.rbegin();it!=pages.rend();++it) audit::apply(*it);
            audit::apply(pages.front());
            auto actual=audit::digest();
            assert(worldProps.count==PropCount && collectedItems.size()==512);
            assert(!std::memcmp(&actual,&expected,sizeof(expected)));
            resetPickups();
            progress={5,3,1};
            restoreStandbyDeaths(backup);
            assert(audit::confirmed.empty() && !worldProps.count && collectedItems.empty());
            progress={}; slot=0;
            puts("PASS promoted host death history, full destruction history, reordered rejoin and restart reset");
        }
        {
            for(bool enabled:{false,true}) for(unsigned seats=2;seats<=4;++seats) for(unsigned skill=0;skill<=AgainstAllOdds;++skill) {
                sessionSkill=skill;sessionSeats=seats;
                silver=enabled;
                auto flags=sessionFlags();
                sessionSkill=1;sessionSeats=4;
                silver=!enabled;
                readSessionFlags(flags|(99u<<8)|9u);
                assert(difficulty()==skill && playerLimit()==seats && silverWeapons()==enabled);
            }
            silver=false;
            puts("PASS silver weapons independent of difficulty, player limit and retry flags");
            for(unsigned mask=0;mask<=MovementMask;++mask) {
                sessionMovement=mask;
                auto hello=sessionFlags(RulePacket::Hello)|(8u<<8)|(99u<<16)|0x7fu;
                auto play=sessionFlags()|(99u<<8)|9u|DockReady|DockSkip;
                sessionMovement=0;
                readSessionFlags(hello,RulePacket::Hello);
                assert(movementRules()==mask && ((hello>>8)&15)==8);
                sessionMovement=0;
                readSessionFlags(play);
                assert(movementRules()==mask && (play&15)==9);
                for(auto rule:{Ads,Lean,Sprint}) {
                    assert(!allowed(rule,false) && allowed(rule,true));
                    slot=2;
                    toggleMovement(rule);
                    assert(allowed(rule,false)==bool(mask&rule) && allowed(rule,true)==bool(mask&rule));
                    slot=0;
                }
            }
            sessionMovement=0;
            puts("PASS all eight host movement settings, lobby, campaign and solo preferences");
            for(unsigned d=0;d<=AgainstAllOdds;d++) assert(nativeSkill(d)==(d==4?3:d));
            assert(!againstAllOdds()); // disconnected, even with the last selection cached
            for(unsigned flags=0;flags<=255;flags++) {
                auto mask=oddsPackMask(uint8_t(flags));
                assert(bool(mask&4)==bool(flags&2) && (mask&~4u)==(flags&~4u));
            }
            assert(OddsHealth==375.f && OddsHealth*2==BlackOpsHealth);
            puts("PASS Against All Odds half health, pack masks and native skill");
            sessionSkill=1;sessionSeats=4;
            assert(!begin(true,0,1,2,Route::Lan,5,4));
            assert(!begin(true,0,1,2,Route::Lan,1,5));
            assert(!begin(false,0,1,3,Route::Lan,1,2));
            puts("PASS all difficulty and player limit combinations, invalid settings and excess seat rejected");
            // Exercise the title menu with the same UDP links used by LAN.
            slot=2;
            links[0]=std::make_unique<Link>(htonl(INADDR_LOOPBACK),43941,43940,45);
            Link host(0,43940,43941,45);
            auto& client=*links[0];
            assert(titleLobby(true,false)==StartState::Waiting);
            assert(client.localReady==0 && poll().count==1);
            host.localReady=16;
            host.members=3;
            host.peerSeat=2;
            for(int i=0;i<50 && !client.connected(Clock::now());++i) {
                sessionSkill=AgainstAllOdds;sessionSeats=2;silver=true;
                host.tick({},Clock::now());
                sessionSkill=1;sessionSeats=4;silver=false;
                client.tick({},Clock::now());
                Sleep(5);
            }
            assert(titleLobby(true,false)==StartState::Ready);
            assert(client.localReady==16 && poll().count==2);
            assert(againstAllOdds() && playerLimit()==2);
            assert(silverWeapons());
            toggleSilverWeapons();
            assert(silverWeapons()); // clients cannot change the host's choice
            silver=false;
            sessionSkill=1;sessionSeats=4;
            for(unsigned mask:{7u,15u,3u}) {
                host.members=mask;host.heartbeat={};
                host.tick({},Clock::now());
                for(int i=0;i<30 && client.members!=mask;++i) {
                    Sleep(5);client.tick({},Clock::now());
                }
                assert(poll().count==(mask==15?4:mask==7?3:2));
            }
            for(unsigned page=1;page<=8;++page){
                client.localReady=16;
                client.peerReady=16|32;
                client.peerPage=page;
                client.frame=Clock::now();
                // Queue an older selection for the pump inside titleLobby.
                Packet stale{0x354e4c42,45,0,{}};
                stale.stamps[0]=coopbuild::id;
                stale.members=3|16|(((page%8)+1)<<8);
                host.transmit(&stale,sizeof(stale));
                Sleep(5);
                assert(titleLobby(true,false)==StartState::Launch);
                client.tick({},Clock::now());
                assert(client.peerPage==page%8+1 && missionChoice()==page-1);
            }
            choice=0;needHostMap=false;
            puts("PASS all eight lobby maps survive reordered hellos during launch");
            links[0].reset();
            slot=1;
            for(auto& l:links) {l=std::make_unique<Link>();l->hosting=true;}
            assert(poll().count==1);
            for(int i=0;i<3;++i) {
                links[i]->seen=Clock::now();
                assert(poll().count==i+2);
                assert(titleLobby(true,false)==StartState::Waiting);
                links[i]->peerReady=16;
                assert(titleLobby(true,false)==StartState::Ready);
            }
            for(auto& l:links) l.reset();
            slot=0;
            puts("PASS lobby readiness and host/guest counts from one to four players");
        }
        {
            Link listener(0, 43910, 43911, 44);
            Link joining(htonl(INADDR_LOOPBACK), 43911, 43910, 44);
            assert(listener.searching && listener.hosting);
            auto at = Clock::now();
            for (int i = 0; i < 20; i++) {
                joining.tick({}, at);
                listener.tick({}, at);
                Sleep(5);
            }
            assert(listener.connected(at) && joining.connected(at));
            assert(!listener.searching && !listener.live && !joining.live);
            joining.tick(sample, at);
            Sleep(10);
            listener.tick(sample, at);
            assert(listener.active(at) && listener.remote.magazine == 8);
            puts("PASS lobby handshake and transition into the mission");
            // Simulate a host blocked loading assets while the guest sends poses.
            auto resumed=at+std::chrono::seconds(9);
            joining.tick(sample,resumed);
            Sleep(15);
            listener.tick({},resumed);
            assert(!listener.searching && listener.active(resumed));
            puts("PASS queued LAN pose survives a nine-second host loading gap");
            slot=1;
            assert(!remoteSoldierReady(2));
            auto pose=sample;
            pose.trigger=Down;pose.equipped=0;
            roster[1]=pose;motionView[1].advance(pose,at);
            assert(!remoteSoldierReady(2));
            pose.trigger=0;
            roster[1]=pose;motionView[1].advance(pose,at);
            assert(remoteSoldierReady(2));
            roster[1].equipped|=Fallen;
            assert(!remoteSoldierReady(2)); // old rendered pose still standing
            roster[1]=pose;
            assert(remoteSoldierReady(2));
            roster[1]={};motionView[1]={};
            assert(!remoteSoldierReady(2));
            puts("PASS no soldier for empty or orbiting seat, live join and disconnect");

            auto enabled=useAlly();
            useAlly(true);
            progress.level=1;progress.attempt=2;
            for(unsigned i=0;i<2;i++) {
                Follower f{};
                f.actor.key=100+i;f.actor.feet[0]=float(80+i);
                f.bones.count=25;f.motion.speed=2;
                sendFollower(i,f);
            }
            listener.tick(sample,Clock::now()+std::chrono::milliseconds(40));
            // Simulate a fresh guest with no local ally cache.
            for(auto& f:followers) f={};
            slot=2;
            Follower result{};
            for(int i=0;i<30 && !receiveFollower(101,result);i++) {
                Sleep(5);
                joining.tick({},Clock::now());
            }
            for(unsigned i=0;i<2;i++) {
                assert(receiveFollower(100+i,result));
                assert(result.actor.feet[0]==float(80+i) && result.bones.count==25 && result.motion.speed==2);
            }
            for(auto& f:followers) f={};
            progress={};slot=0;useAlly(enabled);
            puts("PASS two campaign allies reach an empty guest cache over UDP");
        }
        {
            Link hostLink(0,43920,43921,44), guestLink(htonl(INADDR_LOOPBACK),43921,43920,44);
            Link router(htonl(INADDR_LOOPBACK),43923,43920,44);
            guestLink.peer.sin_port=htons(43923);
            auto at=Clock::now();
            guestLink.tick({},at);
            auto forward=[&](sockaddr_in dst) {
                Packet data{};
                Sleep(10);
                int n=recv(router.sock,(char*)&data,sizeof(data),0);
                assert(n>0 && n<=DatagramLimit);
                assert(sendto(router.sock,(char*)&data,n,0,(sockaddr*)&dst,sizeof(dst))==n);
                Sleep(10);
            };
            forward(router.peer);
            hostLink.tick({},at);
            assert(hostLink.connected(at) && hostLink.peer.sin_port==htons(43923));
            hostLink.tick({},at);
            auto dst=router.peer;
            dst.sin_port=htons(43921);
            forward(dst);
            guestLink.tick({},at);
            assert(guestLink.connected(at));
            puts("PASS guest behind a UDP source port translator");
        }
        for (float angle : {0.f, 1.f, 2.f, 3.f, 4.f, 5.f}) {
            float f[] = {std::sin(angle) * .7f, .714f, std::cos(angle) * .7f};
            float x, z;
            for (int i = 1; i <= 4; i++) {
                assert(offset(i, f, x, z));
                float forward = x * std::sin(angle) + z * std::cos(angle);
                float right = -x * std::cos(angle) + z * std::sin(angle);
                assert(std::abs(forward - (i == 4 ? 1.5f : 0)) < 1e-5);
                assert(std::abs(right - (i == 2 ? -1.5f : i == 3 ? 1.5f : 0)) < 1e-5);
            }
        }
        float accepted=0;
        assert(openingSpot([&](float scale,float angle) {
            assert(angle==0);
            accepted=scale*1.5f;
            return accepted+.28f<1.35f;
        }));
        assert(std::abs(accepted-1.f)<1e-5);
        assert(!openingSpot([](float,float){return false;}));
        assert(asylumLanding(-369,11.65f,-12)==AsylumLanding::Upper);
        assert(asylumLanding(-374,11.65f,-12)==AsylumLanding::Upper);
        assert(asylumLanding(-374,9.5f,-12)==AsylumLanding::None);
        assert(asylumLanding(-374,8.4f,-12)==AsylumLanding::Lower);
        assert(asylumLanding(-373.5f,-2.18f,-11.5f)==AsylumLanding::Lower);
        assert(asylumLanding(-383,-2.18f,-11.5f)==AsylumLanding::Lower);
        assert(asylumLanding(-350,11.65f,-12)==AsylumLanding::None);
        assert(asylumLanding(-370,11.65f,-25)==AsylumLanding::None);
        puts("PASS Asylum stair landings and lower exit recovery");
        puts("PASS four spawn slots and rotated headings");
        {
            uint8_t active=1;
            uint32_t weapon=0x81695d60;
            int reads=0;
            auto read=[&](uint32_t addr){assert(addr==0x822a78a4);++reads;return weapon;};
            assert(!retireDetachedBullet(active,0x822a78a0,read) && active==1);
            weapon=0; // Death during flight, as in the Naszran Town crash.
            assert(retireDetachedBullet(active,0x822a78a0,read) && !active);
            assert(!retireDetachedBullet(active,0x822a78a0,read));
            active=1;
            assert(retireDetachedBullet(active,0,read) && !active && reads==2);
            puts("PASS in-flight bullet survives valid gun and retires on weapon or shot removal");
        }
        assert(respawnRounds(0,0,30,60,300)==60);
        assert(respawnRounds(0,0,90,90,360)==90);
        assert(respawnRounds(0,0,1,3,2)==2);
        assert(respawnRounds(1,0,30,60,300)==0);
        assert(respawnRounds(0,1,30,60,300)==0);
        assert(reloadState(4,0) && reloadState(0,10));
        assert(!reloadState(1,11) && !reloadState(0,0));
        assert(!enabled() && !useAlly() && !spectating());
        puts("PASS empty-only ammo grant, reload state and solo defaults");
        {
            slot=1;progress={123,4};areaId=0x703;areaMask=3;
            Pose poses[4]{};
            for(int i=0;i<3;i++) {
                links[i]=std::make_unique<Link>();
                auto& peer=*links[i];
                peer.hosting=peer.live=true;
                peer.area=i==0?0x703:0x701;
                peer.last=peer.campaignAt=Clock::now();
                roster[i+1]={{1,2,3},{0,0,1}};
            }
            assert(triggerPoses(poses)==14);
            roster[1].trigger=Down;roster[2].equipped=Fallen;links[2]->area=0x801;
            assert(triggerPoses(poses)==0);
            links[2]->area=0x701;links[2]->last-=std::chrono::seconds(1);
            assert(triggerPoses(poses)==0);
            auto& request=links[2]->campaign;
            request.skip=CreditsRoll;
            request.progress={123,3};
            assert(!skipFilm(CreditsRoll,false));
            request.progress=progress;
            assert(skipFilm(CreditsRoll,false) && skipKey==CreditsRoll);
            for(auto& l:links) l.reset();
            for(auto& p:roster) p={};
            slot=0;areaId=0;areaMask=15;progress={};skipKey=0;skipUntil={};
            puts("PASS four-seat trigger eligibility, stale peers and shared credit skip");
        }
        {
            // Bridge: two script nodes share one soldier definition. P4
            // joins after the first soldier has already been removed.
            constexpr unsigned first=0x9637e47d,second=0x9637e47f,spawn=0x9637e47e;
            slot=4;owner=1;areaId=0x701;areaMask=9;
            waves::add({first,spawn,2,0},false);
            waves::add({first,spawn,1,1},false);
            requestEncounter({first,spawn,0});
            requestEncounter({second,spawn,0});
            bool found=false;
            for(auto& e:encounters.entries) {
                assert(e.node!=first);
                if(e.node==second) {
                    assert(e.wave==2);
                    found=true;
                }
            }
            assert(found);
            unsigned next=0;
            assert(!waveProgress(second,spawn,&next).next && next==2);
            assert(!waveProgress(first,spawn).remaining);
            waves::add({second,spawn,3,4},false);
            assert(waveProgress(first,spawn,&next).next==2 && next==3);
            waves::reset();
            assert(!waveProgress(second,spawn,&next).next && next==0);
            encounters={};slot=0;areaId=0;areaMask=15;
            puts("PASS P4 can request the second Bridge encounter without replaying the first");
        }
        {
            // Foundry handoff. P2 holds an enemy after its script released
            // it on P1. The larger fight packets never reach P2.
            slot=1;owner=1;areaId=0x303;areaMask=3;
            constexpr Encounter actor{0xdb80be7c,0xdb80be7c,1,0};
            Encounter live[EnemyCount]{};
            live[63]=actor;
            publishEncounters(live);
            auto full=encounters;
            live[63]={};
            publishEncounters(live);
            auto empty=encounters;
            assert(full.entries[63].spawn && !empty.entries[63].spawn);
            slot=2;links[0]=std::make_unique<Link>();
            auto& l=*links[0];
            l.live=true;l.last=Clock::now();
            MissingEnemy missing{};
            auto sample=[&](EncounterPacket list,int ms) {
                list.magic=0x434b4c42;
                l.incomingEncounters=list;
                l.encounterAt=Clock::now()+std::chrono::milliseconds(ms);
                return missing.expired(actor);
            };
            Fight f{};
            assert(!readFight(f));
            assert(!sample(empty,-400));
            assert(!sample(full,-200)); // reappeared before expiry
            assert(!sample(empty,-100));
            assert(!missing.expired(actor)); // same packet
            assert(!sample(empty,-800)); // no updates
            auto wrong=empty; wrong.area+=2;
            assert(!sample(wrong,-50) && missing.first==Clock::time_point{});
            wrong=empty; ++wrong.attempt;
            assert(!sample(wrong,-50) && missing.first==Clock::time_point{});
            wrong=empty; ++wrong.controller;
            assert(!sample(wrong,-50) && missing.first==Clock::time_point{});
            // Backdate a previously observed packet, then confirm at 300 and 600ms.
            missing.first=missing.last=Clock::now()-std::chrono::milliseconds(600);
            full.entries[63].wave=2;
            assert(!sample(full,-300) && sample(full,0));
            assert(!sample(empty,-900) && !sample(empty,0));
            links[0].reset();slot=0;areaId=0;areaMask=15;encounters={};
            puts("PASS Foundry replica expiry without fight packets, stale area, attempt, controller and wave checks");
        }
        {
            // Foundry uses separate nodes with a null default soldier ID.
            constexpr unsigned a=0xdb80be7c,b=0xdb80b2bf;
            static_assert(soldierKey(0,a)==a && soldierKey(0,b)==b);
            static_assert(soldierKey(0xdb80be9e,a)==0xdb80be9e);
            static_assert(soldierKey(0,0x8cbc9000)!=soldierKey(0,0xa7a00000));
            slot=4;owner=1;
            requestEncounter({a,soldierKey(0,a),0});
            requestEncounter({b,soldierKey(0,b),0});
            bool sawA=false,sawB=false;
            for(auto& e:encounters.entries) {
                sawA|=e.node==a && e.spawn==a;
                sawB|=e.node==b && e.spawn==b;
            }
            assert(sawA && sawB);
            encounters={};slot=0;
            puts("PASS anonymous soldiers keep separate nonzero encounter keys");
        }
        {
            slot=1; participants=nextState=0; progress={};
            for(auto& l:links) {l=std::make_unique<Link>();l->hosting=true;}
            links[0]->seen=Clock::now()-std::chrono::seconds(5);
            assert(titleLobby(true,true)==StartState::Waiting);
            links[0]->seen={};
            assert(titleLobby(true,false)==StartState::Ready);
            assert(titleLobby(true,true)==StartState::Launch && participants==0);
            assert(nextLobby(true,false,3,true)==StartState::Ready);
            // A guest arriving during briefing is still in the title lobby.
            links[0]->seen=Clock::now();
            assert(nextLobby(true,true,3,true)==StartState::Launch && participants==0);
            nextState=0;progress={55,7};
            assert(nextLobby(true,false,4,false)==StartState::Ready);
            assert(nextLobby(true,true,4,false)==StartState::Launch);
            for(auto& l:links) l.reset();
            slot=0;participants=nextState=0;progress={};
            puts("PASS solo co-op start, late arrival during briefing and solo level transition");
        }
        {
            slot=1;progress={55,7};participants=1;
            for(auto& l:links) l=std::make_unique<Link>();
            auto& h=*links[0];
            h.seen=Clock::now();
            h.localReady=48;h.peerReady=80;
            beginResults(0,false);
            assert(missionChoice()==0 && !upcoming && !h.localReady && !h.peerReady);
            assert(nextLobby(false,false,0,false)==StartState::ReturnLobby);
            assert(nextLobby(true,true,0,false)==StartState::ReturnLobby);
            assert(!prepareMissionLoad()); // Continue during the title fade
            assert(titleLobby(true,true)==StartState::Waiting); // guest still saving
            h.peerReady=16;
            assert(titleLobby(true,true)==StartState::Starting);
            h.peerReady=80;h.peerPage=1;
            assert(titleLobby(true,false)==StartState::Launch && !nextState && !progress.level);
            assert(!prepareMissionLoad()); // lobby ack alone isn't a map commit
            slot=2;progress={55,7};
            beginResults(0,true); // host verdict overrides a differing local tally
            h.campaignAt=Clock::now();h.campaign.next=ReturnLobby;
            h.campaign.progress={55,6};
            assert(nextLobby(true,true,1,false)==StartState::Waiting);
            h.campaign.progress=progress;
            assert(nextLobby(true,false,1,false)==StartState::ReturnLobby);
            assert(!prepareMissionLoad() && !pendingJoin().mission);
            h.peerReady=48;
            assert(titleLobby(true,false)==StartState::Launch && !nextState);
            assert(nextLobby(true,false,0,true)==StartState::Waiting);
            assert(!prepareMissionLoad());
            h.campaign.next=AtSelect|InitialSelect|AllHere|Commit|(2u<<8);
            assert(nextLobby(true,true,0,true)==StartState::Waiting && !prepareMissionLoad());
            h.campaign.next=AtSelect|InitialSelect|AllHere|Commit|(1u<<8);
            assert(nextLobby(true,false,0,true)==StartState::Launch);
            assert(prepareMissionLoad() && pendingJoin().mission==1);
            finishJoin();
            for(auto& l:links) l.reset();
            slot=0;participants=nextState=0;progress={};needHostMap=false;
            puts("PASS side-objective failure returns squad to lobby and waits for saves before retry");
        }
        {
            slot=2;
            links[0]=std::make_unique<Link>();
            auto& h=*links[0];
            h.seen=h.campaignAt=Clock::now();
            h.peerReady=48;h.peerPage=1;
            assert(titleLobby(true,false)==StartState::Launch);
            assert(nextLobby(true,false,0,true,true)==StartState::ReturnLobby);
            assert(titleLobby(true,false)==StartState::ResumeBriefing && !h.localReady);
            assert(titleLobby(true,true)==StartState::Launch);
            h.campaign.next=ReturnLobby;
            assert(nextLobby(true,false,0,true)==StartState::Waiting); // stale cancellation
            h.peerReady=16;
            assert(nextLobby(true,false,0,true)==StartState::ReturnLobby);
            slot=1;nextState=AtSelect|InitialSelect|(1<<8);
            links[1]=std::make_unique<Link>();links[2]=std::make_unique<Link>();
            queueMission();
            assert(nextLobby(true,false,0,true,true)==StartState::ReturnLobby);
            assert(takeMission()==-1 && !h.localReady && !h.peerReady);
            for(auto& l:links) l.reset();
            slot=0;nextState=0;needHostMap=false;
            puts("PASS briefing back, guest return, host cancellation and stale packet rejection");
        }
        {
            slot=2;
            links[0]=std::make_unique<Link>();
            auto& h=*links[0];
            h.campaignAt=h.seen=Clock::now();
            h.peerReady=16; // joined after the title start request
            h.campaign.next=InitialSelect|AtSelect|AllHere|(4<<8);
            assert(titleLobby(true,false)==StartState::Launch && missionChoice()==3);
            assert(nextLobby(true,true,3,true)==StartState::Ready && !prepareMissionLoad());
            h.campaign.next=ReturnLobby;
            assert(nextLobby(true,false,3,true)==StartState::ReturnLobby);
            h.campaign.progress={123,4};
            h.campaign.next=Between|(3<<8);
            assert(titleLobby(true,false)==StartState::Launch && missionChoice()==2);
            assert(nextLobby(true,true,2,true)==StartState::Waiting && !prepareMissionLoad());
            h.campaign.next=ReturnLobby;
            h.campaign.progress.attempt=3;
            assert(nextLobby(true,false,2,true)==StartState::Waiting);
            h.campaign.progress.attempt=4;
            assert(nextLobby(false,false,2,true)==StartState::ReturnLobby);
            assert(!entryMap.page && !prepareMissionLoad());
            slot=1;
            links[1]=std::make_unique<Link>();links[2]=std::make_unique<Link>();
            progress={123,4};
            beginResults(1,true);
            assert(quitTransition() && nextState==ReturnLobby && !upcoming);
            assert(!prepareMissionLoad());
            nextState=0;awaitingBriefing=false;
            assert(!quitTransition()); // ordinary pause quit still leaves the match
            reportMissionFailure();
            assert(quitTransition() && nextState==ReturnLobby);
            slot=2;nextState=0;
            h.campaign.next=Failed|ReturnLobby;
            h.campaignAt=Clock::now();
            assert(hostRetry(false)==Retry::Lobby && !quitTransition());
            assert(hostRetry()==Retry::Lobby && quitTransition());
            assert(nextState==ReturnLobby && !prepareMissionLoad());
            for(auto& l:links) l.reset();
            slot=0;nextState=0;progress={};needHostMap=awaitingBriefing=false;
            missionFailed=retryApplied=false;retryChoice=Retry::None;
            puts("PASS join during save, stale host cancellation, return after results or failure and normal quit");
        }
        {
            for(auto& l:links) l=std::make_unique<Link>();
            // The fifth difficulty is a session flag. A host may have all
            // four players on different native profiles, including no save.
            for(unsigned m=0;m<8;++m) {
                slot=1; participants=7; sessionSkill=AgainstAllOdds; sessionSeats=4;
                silver=(m%2)!=0;
                progress={100+m,1+m};
                beginResults(m,false);
                assert(nextLobby(false,false,m,false)==StartState::ReturnLobby && !upcoming);
                beginResults(m,true);
                unsigned dest=m<7?m+1:7;
                assert(missionChoice()==dest && upcoming==dest+1);
                unsigned page=AtSelect|((dest+1)<<8);
                for(auto& l:links) {
                    l->seen=l->campaignAt=Clock::now();
                    l->campaign.progress=progress;
                    l->campaign.next=page;
                }
                --links[2]->campaign.progress.attempt;
                assert(nextLobby(true,true,dest,false)==StartState::Waiting);
                links[2]->campaign.progress=progress;
                assert(nextLobby(true,true,dest,false)==StartState::Starting);
                assert(!prepareMissionLoad() && takeMission()==-1);
                for(auto& l:links) {
                    l->campaign.next=page|Commit;
                    l->campaign.items[0]=startTicket;
                }
                assert(nextLobby(true,false,dest,false)==StartState::Launch);
                assert(prepareMissionLoad() && takeMission()==int(missionMaps[dest]));
                auto flags=sessionFlags();
                slot=2;sessionSkill=1;silver=false;
                readSessionFlags(flags);
                assert(againstAllOdds() && silverWeapons()==bool(m%2));
                beginResults(m,true);
                auto& host=*links[0];
                host.campaign.next=page|Commit|AllHere;
                assert(nextLobby(true,false,dest,false)==StartState::Launch);
                assert(prepareMissionLoad() && pendingJoin().mission==missionMaps[dest]+1);
                finishJoin();
            }
            slot=0;sessionSkill=1;silver=false;choice=0;participants=nextState=upcoming=0;progress={};
            puts("PASS Against All Odds all eight results, failed objectives, late P4, host commit and final replay");
            for(bool initial:{true,false}) {
                slot=1; participants=7; nextState=0;
                progress=initial?Progress{}:Progress{55,7};
                unsigned page=AtSelect|(initial?unsigned(InitialSelect):0u)|(4u<<8);
                for(auto& l:links) {
                    l->seen=l->campaignAt=Clock::now();
                    l->campaign.progress=progress;
                    l->campaign.next=page;
                }
                auto& last=*links[2];
                last.campaign.next=0; // P4 is still saving
                assert(nextLobby(true,true,3,initial)==StartState::Waiting);
                last.campaign.next=page+256;
                assert(nextLobby(true,true,3,initial)==StartState::Waiting);
                last.campaign.next=page;
                last.campaignAt-=std::chrono::seconds(1);
                assert(nextLobby(true,true,3,initial)==StartState::Waiting);
                last.campaignAt=Clock::now();
                if(!initial) {
                    last.campaign.progress.attempt--;
                    assert(nextLobby(true,true,3,false)==StartState::Waiting);
                    last.campaign.progress=progress;
                }
                assert(nextLobby(true,false,3,initial)==StartState::Ready);
                assert(nextLobby(true,true,3,initial)==StartState::Starting);
                auto committed=nextState;
                assert(nextLobby(true,false,3,initial)==StartState::Starting);
                for(auto& l:links){
                    l->compactPeer=true;
                    l->campaign.next=page|Commit;
                    l->campaign.items[0]=startTicket;
                }
                last.campaign.items[0]^=1;
                assert(nextLobby(true,false,3,initial)==StartState::Starting);
                links[0]->campaign.next=0; // Already acknowledged and loading
                last.campaign.items[0]=startTicket;
                // A delayed participant's map packet can precede its hello.
                participants=3;last.seen={};last.peerReady=0;
                last.campaign.next=page;
                assert(nextLobby(true,false,3,initial)==StartState::Starting);
                assert(participants==7);
                last.campaign.next=page|Commit;
                assert(nextLobby(true,false,3,initial)==StartState::Launch);
                for(slot=2;slot<=4;slot++) {
                    nextState=0;
                    links[0]->campaign.next=page|AllHere;
                    assert(nextLobby(true,true,3,initial)==StartState::Ready);
                    links[0]->campaign.next=committed;
                    assert(nextLobby(true,false,3,initial)==StartState::Launch);
                    auto& link=*links[0];
                    link.live=false;
                    assert(prepareMissionLoad() && pendingJoin().mission==4 && !pendingJoin().attempt);
                    link.live=true;link.last=link.campaignAt=Clock::now();
                    link.campaign.next=0;link.campaign.progress={55,7};
                    link.campaign.mission=6;
                    assert(!resolveJoinAttempt(4,55));
                    link.campaign.mission=4;
                    assert(!resolveJoinAttempt(4,56));
                    if(initial){
                        link.campaign.mission=0;
                        link.campaign.next=committed+256;
                        assert(!resolveJoinAttempt(4,55));
                        link.campaign.next=committed;
                        link.campaignAt-=std::chrono::seconds(1);
                        assert(!resolveJoinAttempt(4,55));
                        link.campaignAt=Clock::now();
                    }
                    assert(resolveJoinAttempt(4,55)==7);
                    finishJoin();
                    link.campaign.progress=progress;
                    link.campaign.mission=0;
                }
            }
            for(auto& l:links) l.reset();
            slot=0; participants=nextState=0; progress={}; needHostMap=false;
            {
                // Guest at the briefing when the host's last start packet
                // was lost. Only a live world for this exact map can recover.
                slot=2;links[0]=std::make_unique<Link>();
                auto& h=*links[0];
                h.live=true;h.last=Clock::now();
                h.campaign.progress={55,7,11};
                h.campaign.mission=1;
                h.campaignAt=h.last-std::chrono::seconds(2);
                assert(nextLobby(true,false,0,true)==StartState::Waiting);
                h.campaignAt=h.last;
                assert(nextLobby(true,false,1,true)==StartState::Waiting);
                h.campaign.next=Failed;
                assert(nextLobby(true,false,0,true)==StartState::Waiting);
                h.campaign.next=0;
                assert(nextLobby(true,false,0,true)==StartState::Launch);
                assert(prepareMissionLoad() && pendingJoin().mission==1);
                finishJoin();
                nextState=0;progress={55,7};
                assert(nextLobby(true,false,0,false)==StartState::Waiting);
                h.campaign.progress={99,8,12};
                assert(nextLobby(true,false,0,false)==StartState::Launch);
                assert(prepareMissionLoad() && pendingJoin().mission==1);
                finishJoin();nextState=0;
                static_assert(resultsBriefing(6)==7 && resultsBriefing(7)==7);
                h.campaign.mission=9;
                h.campaign.progress=progress;
                assert(nextLobby(true,false,7,false)==StartState::Waiting);
                h.campaign.progress.attempt++;
                assert(nextLobby(true,false,7,false)==StartState::Launch);
                assert(prepareMissionLoad() && pendingJoin().mission==9);
                finishJoin();nextState=0;progress={};slot=0;links[0].reset();
                puts("PASS missed start recovery at initial, next and replay briefings");
            }
            puts("PASS host-only briefing start, four seats, save delay, stale and mismatched maps");
            {
                slot=2;links[0]=std::make_unique<Link>();
                auto& h=*links[0];h.live=true;h.last=h.campaignAt=Clock::now();
                h.campaign.progress={2913031088u,1,11};
                h.campaign.next=0x10f; // Veblensk commit with live objectives, no mission field
                joining={1,0,0,false};mapLocked=true;
                assert(resolveJoinAttempt(1,2913031088u)==1);
                finishJoin();
                slot=1;areaId=1;nextState=0x10f;
                Progress remote{};
                exchangeProgress(h.campaign.progress,remote);
                assert(!nextState);
                progress={};areaId=0;slot=0;links[0].reset();
                puts("PASS Veblensk stale briefing commit with live host objectives");
            }
        }
        {
            auto now=Clock::now();
            slot=1; owner=1; areaId=0;
            for(int i=0;i<3;i++){
                links[i]=std::make_unique<Link>();
                auto& peer=*links[i];
                peer.hosting=peer.live=true;
                peer.last=peer.seen=now;
                peer.area=0x401;
                peer.assigned=i+2;
            }
            pump({},now);
            for(auto& l:links) assert(!l->assigned);
            authorize(0,{70,80,0,90});
            streamingArea(0x401,1);
            pump({},now);
            assert(controlsEnemies() && encounters.entries[0].spawn==80);
            for(auto& l:links)assert(l->assigned==1 && l->group==15);
            links[1]->area=0x403;
            pump({},now);
            assert(links[1]->assigned==3 && links[0]->assigned==1);
            for(auto& l:links)l.reset();
            slot=0;areaId=streamState=0;areaMask=15;encounters={};board={};
            puts("PASS early P2-P4 wait for host, preserve initial spawns and delegate later areas");
        }
        {
            slot=4;owner=1;areaId=0x101;areaMask=15;
            links[0]=std::make_unique<Link>();
            auto& link=*links[0];
            link.last=link.encounterAt=Clock::now();link.live=true;
            link.incomingEncounters.entries[0]={0x255bb20a,0x255bb20b,0};
            Encounter entry{};
            assert(streamingArea(0x103,2)==0x101);
            assert(encounter(0x255bb20a,entry) && entry.spawn==0x255bb20b);
            assert(terrainSnapshot(areaId,streamState)==0x20103);
            assert(streamingArea(0x103,2|256)==0x103);
            assert(!enemyOwner() && !link.incomingEncounters.entries[0].node);
            for(unsigned map:missionMaps) for(unsigned current=1;current<=7;++current) {
                unsigned odd=(map<<8)|(current|1);
                for(unsigned stream:{current,current|256u}) {
                    auto group=simulationArea(odd,stream);
                    assert(terrainSnapshot(group,stream)==(odd|(stream<<16)));
                    assert(group==((current&1 || stream&256)?odd:odd-2));
                }
            }
            assert(simulationArea(0x105,0)==0x105 && simulationArea(0x105,2)==0x105);
            links[0].reset();slot=0;owner=1;areaId=streamState=0;areaMask=15;
            puts("PASS P4 keeps corridor encounters until activation and reports the resident terrain");
        }
        {
            auto at=Clock::now();
            clearBackup();
            slot=1; owner=1; areaId=501; session=71; progress={5,1};
            std::unique_ptr<Link> clients[3];
            for(unsigned i=0;i<3;i++) {
                int port=44000+2*i;
                links[i]=std::make_unique<Link>(htonl(INADDR_LOOPBACK),port,port+1,91);
                clients[i]=std::make_unique<Link>(htonl(INADDR_LOOPBACK),port+1,port,91);
                auto& h=*links[i];
                auto& g=*clients[i];
                h.live=g.live=true;
                h.last=g.last=at;
                g.remote.equipped=session<<8;
                h.remote=sample;
                h.area=503+i*2;
                h.assigned=i+2;
                h.reportedOwner=true;
                h.combat.enemies[0].key=100+i;
            }
            outgoing.enemies[0].key=99;
            sampledAt[0]=at;
            rememberPickup(676,false);
            publishBackup(sample,at);
            Sleep(20);
            for(unsigned i=0;i<3;i++) {
                clearBackup();
                slot=i+2;owner=1;
                clients[i]->tick({},at);
                assert(backup.team.host==71 && backup.count==1 && backup.journal[0]==676);
                for(unsigned j=0;j<4;j++) {
                    bool found=false;
                    for(auto& page:backup.pages)
                        if(page.controller==j+1 && page.enemies[0].key==99+j) found=true;
                    assert(found);
                }
                auto stale=backup.team;
                stale.transition=Failed;
                Packet wire{};
                std::memcpy(&wire,&stale,sizeof(stale));
                acceptBackup(wire,sizeof(stale),71,at);
                assert(!backup.team.transition);
                stale.sequence++;
                std::memcpy(&wire,&stale,sizeof(stale));
                acceptBackup(wire,sizeof(stale),72,at);
                assert(!backup.team.transition && !missionFailed && !controlsEnemies());
                assert(outgoing.enemies[0].key==99 && areaId==501);
            }
            slot=2;
            auto& t=backup.team;
            t.players[1].equipped=session<<8;
            t.players[2].equipped=75<<8;
            assert(candidate(14)==2 && candidate(12)==3 && candidate(8)==4);
            assert(eligible(t));
            t.transition=Failed;
            assert(!eligible(t));
            t.transition=0;
            Election vote{0x56424c4b,91,t.host,t.level,t.attempt,t.voters,2,3,75};
            Packet packet{};
            auto from=endpoint(t,3);
            auto sendVote=[&] {
                std::memcpy(&packet,&vote,sizeof(vote));
                electionMessage(packet,from,at);
            };
            vote.host++;
            sendVote();
            assert(handoff.votes[2]==Clock::time_point{});
            vote.host--;
            sendVote();
            assert(handoff.votes[2]==at && !handoff.accepted);
            links[0]->wasPlaying=true;
            links[0]->remote.equipped=t.host<<8;
            links[0]->seen=at;
            migrate(at+std::chrono::seconds(5));
            assert(slot==2 && !controlsEnemies()); // P4 has not voted
            puts("PASS successor selection, transition guard, stale vote and missing voter");
            // A downed player can inherit the running mission, but a
            // failed mission or an in-flight map commit cannot change host.
            t.players[1].equipped|=Fallen;
            t.players[1].trigger|=Down;
            t.voters=2;
            auto later=at+std::chrono::seconds(9);
            for(unsigned phase:{unsigned(Between),unsigned(AtSelect),unsigned(Commit),unsigned(Failed)}) {
                t.transition=phase;
                migrate(later);
                assert(slot==2 && !controlsEnemies());
            }
            t.transition=0;
            nextState=Commit;
            migrate(later);
            assert(slot==2 && !controlsEnemies());
            nextState=0;
            missionFailed=true;
            migrate(later);
            assert(slot==2 && !controlsEnemies());
            t.transition=Failed;
            assert(eligible(t));
            retryApplied=true;
            assert(!eligible(t));
            retryApplied=missionFailed=false;
            nextState=AtSelect|(4u<<8);
            t.transition=nextState|AllHere;
            assert(eligible(t));
            t.transition=AtSelect|(5u<<8);
            assert(!eligible(t));
            t.transition=nextState|Commit;
            assert(!eligible(t));
            nextState=t.transition=0;
            assert(eligible(t));
            migrate(later);
            assert(slot==1 && controlsEnemies() && progress.level==5 && progress.attempt==1);
            puts("PASS downed successor, matching failure and briefing, conflicting page and partial commit guards");
            handoff={};
            promotedUntil={};
            resetPickups();
            assert(!backup.team.host && !backup.count);
            for(auto& lnk:links) lnk.reset();
            slot=0;areaId=0;session=0;
            puts("PASS P2-P4 passive copies across four areas, stale/session rejection and reset");
        }
        {
            // Simulate an EOS owner notification. No timeout election and
            // no new lobby ID, even when the owner was the last seat.
            const auto now=Clock::now();
            slot=4;owner=1;areaId=701;progress={7,2};
            links[0]=std::make_unique<Link>();
            links[0]->serverSeat=4;links[0]->room=123456789;
            links[0]->wasPlaying=true;links[0]->received=999;
            migrate(now+std::chrono::seconds(60));
            assert(slot==4 && !controlsEnemies());
            changeServerOwner(4,now,4);
            assert(slot==4 && !links[0]->hosting && links[0]->serverSeat==4 &&
                   !links[0]->received && !links[1] && !links[2]);
            board.seats[3].kills=17;
            nextState=AtSelect|AllHere|(8u<<8);
            changeServerOwner(1,now,3);
            assert(slot==1 && controlsEnemies() && board.seats[0].kills==17 &&
                   participants==3 && nextState==(AtSelect|(8u<<8)));
            for(unsigned i=0;i<3;i++) {
                auto& l=*links[i];
                assert(l.hosting && l.serverSeat==i+2 && l.room==123456789 &&
                       l.connected(now)==(i<2));
            }
            assert(progress.level==7 && progress.attempt==2);
            changeServerOwner(4,now,4);
            assert(slot==4 && !links[0]->hosting && links[0]->wasPlaying &&
                   links[0]->serverSeat==4 && !links[1] && !links[2]);
            for(auto& l:links)l.reset();
            slot=0;areaId=participants=nextState=0;progress={};board={};clearBackup();
            puts("PASS server route handoff, P4 promotion, retained room, seats, score and next mission");
        }
        {
            slot=1;choice=0;
            TeamHits seen{};
            assert(seen.accept({1,100},1)==100);
            assert(!seen.accept({1,100},1) && !seen.accept({1,90},1));
            assert(seen.accept({1,210},1)==110);
            assert(!seen.accept({1,300},2) && seen.accept({2,50},2)==50);
            assert(!friendlyFire());
            toggleFriendlyFire();
            resetPickups();
            assert(friendlyFire());
            for(slot=2;slot<=4;slot++) {
                toggleFriendlyFire();
                assert(friendlyFire());
            }
            slot=1;toggleFriendlyFire();
            assert(!friendlyFire());
            puts("PASS friendly fire defaults off, host control and mission reset");
            assert(!respawnLimit() && canRespawn());
            changeRespawns(1);
            resetPickups();
            assert(respawnLimit()==1 && canRespawn());
            usedRespawn();
            assert(!canRespawn() && scores().seats[0].respawnsUsed==1);
            slot=2;changeRespawns(1);
            assert(respawnLimit()==1 && !canRespawn());
            slot=1;resetPickups();
            assert(respawnLimit()==1 && canRespawn() && !scores().seats[0].respawnsUsed);
            changeRespawns(-1);
            usedRespawn();
            assert(!respawnLimit() && canRespawn());
            resetPickups();
            puts("PASS host respawn limit, attempt reset and unlimited mode");
            unsigned fallen=0;
            board.mask=7;
            roster[1].equipped=Fallen;
            roster[2].trigger=Down; // waiting to join
            roster[3].equipped=Fallen; // disconnected
            localScoreFallen=true;
            scores(&fallen);
            assert(fallen==3);
            roster[1]={};localScoreFallen=false;
            scores(&fallen);
            assert(!fallen);
            roster[2]={};roster[3]={};board={};
            puts("PASS scoreboard marks fallen players only, clearing on respawn");
            unsigned maps[]={0,1,5,3,4,6,7,8};
            for(auto id:maps) {
                queueMission();
                assert(takeMission()==int(id) && takeMission()==-1);
                chooseMission(1);
            }
            chooseMission(-1);
            assert(missionChoice()==7);
            slot=3; chooseMission(1); queueMission();
            assert(missionChoice()==7 && takeMission()==-1);
            choice=0;
            progress={5,1}; session=123;
            auto command=[](const char* line){
                chatKey('Y');
                while(*line)chatKey(*line++);
                chatKey(13);
            };
            command("/host p4");
            assert(!std::strcmp(chatView().lines[3],"HOST ONLY"));
            command("/kick p2");
            assert(!std::strcmp(chatView().lines[3],"HOST ONLY") && kickedSessions.empty());
            command("/ban p2");
            assert(!std::strcmp(chatView().lines[3],"HOST ONLY") && roomBans.empty());
            slot=1;
            command("/host p1");command("/host p22");command("/host p2 nope");
            assert(!transfer.target && !std::strcmp(chatView().lines[3],"USE /HOST P2, P3 OR P4"));
            command("/host p4");
            assert(!transfer.target && !std::strcmp(chatView().lines[3],"PLAYER NOT CONNECTED"));
            command("/ban p1");command("/ban p22");command("/ban p2 nope");
            assert(roomBans.empty());
            command("/ban p4");
            assert(!std::strcmp(chatView().lines[3],"PLAYER NOT CONNECTED"));
            {
                links[1]=std::make_unique<Link>(htonl(INADDR_LOOPBACK),44038,44039,91);
                Link removed(htonl(INADDR_LOOPBACK),44039,44038,91);
                links[0]=std::make_unique<Link>(htonl(INADDR_LOOPBACK),44036,44037,91);
                Link remaining(htonl(INADDR_LOOPBACK),44037,44036,91);
                auto play=[&](Link& guest,Link& host,unsigned who){
                    auto player=sample;
                    player.equipped=who<<8;
                    guest.next={};guest.tick(player,Clock::now());
                    Sleep(20);host.tick({},Clock::now());
                    return host.active(Clock::now()) && incarnation(host.remote)==who;
                };
                assert(play(remaining,*links[0],777));
                assert(play(removed,*links[1],session));
                command("/KICK p3");
                assert(kickedSessions.count(connectionKey(clientKey(91),session)));
                assert(!kickedSessions.count(connectionKey(clientKey(91),session+1)));
                assert(roomBans.empty() && !links[1]->live);
                Sleep(20);removed.tick({},Clock::now());
                assert(removedByHost && !banNotice);
                removedByHost=false;
                ++session;
                assert(play(remaining,*links[0],777));
                assert(play(removed,*links[1],session));
                command("/BaN  P3 ");
                assert(roomBans.count(clientKey(91)) && !links[1]->live);
                assert(!std::strcmp(chatView().lines[3],"P3 BANNED FROM ROOM"));
                Sleep(20);
                removed.tick({},Clock::now());
                assert(removedByHost && banNotice);
                removedByHost=false;
                Packet hello{0x354e4c42,91};
                hello.stamps[0]=coopbuild::id;hello.stamps[2]=session+1;
                auto reconnect=[&](unsigned key){
                    hello.stamps[3]=key;
                    removed.transmit(&hello,sizeof hello);
                    Sleep(20);links[1]->tick({},Clock::now());
                    return links[1]->connected(Clock::now());
                };
                assert(!reconnect(clientKey(91)));
                assert(reconnect(clientKey(91)^1u));
                assert(play(remaining,*links[0],777));
                links[0].reset();links[1].reset(); roomBans.clear();kickedSessions.clear();banNotice=false;--session;
            }
            resetChat();slot=3;
            puts("PASS host-only kick and ban, invalid slots, UDP notice, blocked reconnect and vacant slot reuse");
            {
                // A room has only heartbeats until the players enter the world.
                Link host(0,44034,44035,91),guest(htonl(INADDR_LOOPBACK),44035,44034,91);
                host.peerSeat=3;
                progress={};
                guest.tick({},Clock::now());
                Sleep(10);slot=1;host.tick({},Clock::now());host.tick({},Clock::now());
                Sleep(10);slot=3;guest.tick({},Clock::now());
                auto now=Clock::now();
                assert(!host.active(now) && !guest.active(now));
                assert(host.connected(now) && guest.connected(now) && host.helloIdentity==session);
                myName="BRAVO";
                chatKey('Y');chatKey('H');chatKey('i');chatKey(13);
                guest.tick({},Clock::now());
                resetChat();slot=1;myName="ALPHA";progress={5,1};
                Sleep(10);host.tick({},Clock::now());
                assert(!std::strcmp(chatView().lines[3],"BRAVO  Hi"));
                resetChat(true);
                assert(!std::strcmp(chatView().lines[3],"BRAVO  Hi"));
                chatKey('Y');chatKey('O');chatKey('K');chatKey(13);
                host.nextChat={};host.tick({},Clock::now());
                resetChat();slot=3;myName.clear();progress={};
                Sleep(10);guest.tick({},Clock::now());
                assert(!std::strcmp(chatView().lines[3],"ALPHA  OK"));
                auto fake=chat[3].msg;fake.source=3;fake.room=91;fake.identity=session+1;
                guest.transmit(&fake,sizeof(fake));
                resetChat();slot=1;Sleep(10);host.tick({},Clock::now());
                assert(!chatView().lines[3][0]);
                slot=3;progress={5,1};
                puts("PASS named lobby chat before spawning, across different pages and invalid session rejection");
            }
            const std::string full=std::string("Meet me by the stairs! ")+std::string(31,'x');
            assert(full.size()==54);
            chatKey('Y');
            for(char ch:full)chatKey(ch);
            chatKey('Z');
            assert(chatView().draft==full);
            chatKey(13);
            assert(chatView().lines[3]=="P3  "+full);
            auto longPacket=chat[3].msg;
            resetChat();
            chatKey('Y'); chatKey('a'); chatKey(27);
            assert(!typing() && !chatView().lines[3][0]);
            chatKey('Y');chatKey('h');chatKey('x');chatKey(8);chatKey('i');chatKey(13);
            assert(!std::strcmp(chatView().lines[3],"P3  hi"));
            auto m=chat[3].msg;
            resetChat();slot=1;
            Link listener(htonl(INADDR_LOOPBACK),44030,44031,91),client(htonl(INADDR_LOOPBACK),44031,44030,91);
            auto at=Clock::now();
            listener.last=at;listener.live=true;listener.peerSeat=3;
            listener.remote.equipped=session<<8;
            auto send=[&](){
                m.room=91;
                sendto(client.sock,(char*)&m,sizeof(m),0,(sockaddr*)&client.peer,sizeof(client.peer));
                Sleep(10);listener.tick({},at);
            };
            m.source=4;send();assert(!chatView().lines[3][0]);
            m.source=3;send();send();assert(!std::strcmp(chatView().lines[3],"P3  hi") && !chatView().lines[2][0]);
            slot=4;
            Link forwarder(htonl(INADDR_LOOPBACK),44032,44033,91),receiver(htonl(INADDR_LOOPBACK),44033,44032,91);
            forwarder.peerSeat=4;forwarder.tick(sample,Clock::now());
            resetChat();Sleep(20);receiver.tick({},Clock::now());
            assert(!std::strcmp(chatView().lines[3],"P3  hi"));
            assert(!chatView().down[3]);
            resetChat();slot=1;
            longPacket.sequence=++chatSeq;
            m=longPacket;send();
            assert(chatView().lines[3]=="P3  "+full);
            m.text[ChatLimit]='x';m.sequence=++chatSeq;send();
            assert(!chatView().lines[2][0]);
            puts("PASS mixed-case 54-character chat over UDP and unterminated input rejection");
            resetChat(); slot=3; myName="RAVEN";
            playerDeath();
            assert(chatView().down[3] && !std::strcmp(chatView().lines[3],"RAVEN down"));
            m=chat[3].msg;
            resetChat(); slot=1; myName.clear();
            std::memcpy(listener.remote.name,"RAVEN",5);
            send(); send();
            auto hostView=chatView();
            std::memcpy(roster[2].name,"RAVEN",6);
            healedBy(3);
            auto notice=chatView();
            assert(notice.healed[3] && !std::strcmp(notice.lines[3],"RAVEN healed you"));
            assert(hostView.down[3] && !std::strcmp(hostView.lines[3],"RAVEN down") && !hostView.lines[2][0]);
            slot=4;
            forwarder.tick(sample,Clock::now()+std::chrono::milliseconds(200));
            resetChat(); Sleep(20); receiver.tick({},Clock::now());
            auto guestView=chatView();
            assert(guestView.down[3] && !std::strcmp(guestView.lines[3],"RAVEN down") && !guestView.lines[2][0]);
            playerDeath();
            assert(chatView().down[3] && !std::strcmp(chatView().lines[3],"P4 down"));
            assert(!guestView.healed[3] && !guestView.healed[2]);
            puts("PASS private green healing notice");
            auto saved=roster[2];
            roster[2].aim[0]=roster[2].aim[1]=0;roster[2].aim[2]=1;
            roster[2].trigger=Down;
            roster[2].magazine=loadout(17,248)|(4u<<15)|(3u<<30)|250u;
            auto& spectator=roster[2];
            assert(backWeapon(spectator)==17 && tossSerial(spectator)==248);
            assert((spectator.magazine&MagazineMask)==250 && spectator.magazine>>30==3);
            spectator.equipped=0;
            assert(chatView().spectators.empty()); // free entry
            spectator.equipped=Fallen;
            assert(chatView().spectators=="RAVEN spectating you");
            spectator.magazine=2u<<15;
            assert(chatView().spectators.empty());
            spectator.magazine=0;
            assert(chatView().spectators.empty()); // self orbit
            roster[2]=saved;
            puts("PASS back weapon and grenade serial coexist with packs, watched seat and ammo");
            puts("PASS red death notices, name fallback, duplicate suppression and guest relay");
            resetChat();session=0;progress={};slot=0;
            puts("PASS eight host-only missions, chat edit/cancel, sender validation, dedup and relay");
        }
        ammo(15, 14);
        ammo(14, 14);
        {
            slot=2;
            links[0]=std::make_unique<Link>(htonl(INADDR_LOOPBACK),43902,43901,91);
            links[0]->live=true;
            links[0]->last=Clock::now();
            {
                Follower sample{},received{};
                sample.actor.key=0xf337be34;
                sample.motion.speed=4.5f;
                sendFollower(0,sample);
                assert(!receiveFollower(sample.actor.key,received));
                slot=1;
                sendFollower(0,sample);
                assert(!receiveFollower(sample.actor.key,received));
                slot=2;
                assert(receiveFollower(sample.actor.key,received) && received.motion.speed==4.5f);
                assert(!receiveFollower(123,received));
                followers[0].at-=std::chrono::seconds(1);
                assert(!receiveFollower(sample.actor.key,received));
                puts("PASS campaign ally authority, identity and stale snapshot expiry");
                auto previous=owner.load();
                owner=2;
                float pos[]={-11.6f,4.74f,-173.2f};
                reportDeath({123,0,{}});
                syncHealthPack(123,pos);
                links[0]->incoming=fight;
                links[0]->fightAt=Clock::now();
                owner=1;
                float guest[]={-13,5,-174};
                syncHealthPack(124,guest);
                assert(guest[0]==-13);
                syncHealthPack(123,guest);
                assert(!std::memcmp(pos,guest,sizeof(pos)));
                links[0]->receivedLoot.area=areaId;
                links[0]->receivedLoot.items[31]={555,{1,2,3}};
                links[0]->lootReceived=Clock::now();
                syncLoot(3,555,guest);
                assert(guest[0]==1 && guest[1]==2 && guest[2]==3);
                rememberPickup(123,true);
                rememberPickup(123,true);
                assert(collected(123) && pickupCount==1);
                resetPickups();
                assert(!collected(123) && pickupCount==0);
                puts("PASS health pack position, deduplication and level reset");
                {
                    auto oldArea=areaId;
                    areaId=0x405;
                    GunDrop drop{},result[2]{};
                    drop.weapon=4;drop.ammo=7;
                    drop.transform[0]=drop.transform[5]=drop.transform[10]=1;
                    auto key=publishDrop(drop);
                    assert(key && currentDrops(result,2)==1 && result[0].ammo==7);
                    rememberDrop(result[0],false);
                    assert(currentDrops(result,2)==1 && !gunDrops[0].pending);
                    areaId=0x407;
                    assert(!currentDrops(result,2));
                    areaId=0x405;
                    consume(key);
                    rememberDrop(result[0],false);
                    assert(!currentDrops(result,2));
                    resetPickups();
                    assert(gunDrops.empty());
                    areaId=oldArea;
                    puts("PASS weapon drop ammo, echo, area, pickup and mission reset");
                }
                owner=1;
                auto& link=*links[0];
                link.campaignAt=link.last=link.seen=Clock::now();
                link.campaign.mission=2;
                link.campaign.progress={0x3137b2ac,7,16};
                assert(titleLobby(true,false)==StartState::Join);
                assert(!pendingJoin().mission);
                link.campaign.mission=3;
                assert(titleLobby(true,true)==StartState::Waiting);
                for(unsigned id:{4u,5u,6u,7u,8u,9u}) {
                    link.campaign.mission=id;
                    assert(titleLobby(true,false)==StartState::Join);
                }
                link.campaign.mission=2;
                link.campaign.returning=1;
                assert(titleLobby(true,false)==StartState::Rejoin);
                link.campaign.next=AtSelect;
                assert(titleLobby(true,true)==StartState::Waiting);
                link.campaign.next=0;
                link.campaignAt-=std::chrono::seconds(2);
                assert(titleLobby(true,true)==StartState::Waiting);
                link.campaignAt=Clock::now();
                assert(titleLobby(true,true)==StartState::Launch);
                link.campaignAt-=std::chrono::seconds(2);
                assert(!prepareMissionLoad());
                link.campaignAt=Clock::now();
                link.campaign.mission=3;
                assert(!prepareMissionLoad());
                link.campaign.mission=6;
                assert(prepareMissionLoad() && pendingJoin().mission==6 && pendingJoin().late);
                link.campaign.mission=2;
                assert(prepareMissionLoad() && pendingJoin().mission==6 && pendingJoin().late);
                finishJoin();
                assert(titleLobby(true,true)==StartState::Launch);
                assert(prepareMissionLoad());
                puts("PASS refreshed host map, invalid ID rejection and map lock during load");
                resetPickups();
                assert(pendingJoin().mission==2 && pendingJoin().attempt==7 &&
                       pendingJoin().level==0x3137b2ac);
                finishJoin();
                assert(!pendingJoin().mission);
                progress=link.campaign.progress;
                {
                    const auto oldArea=areaId;
                    const auto oldSlot=slot.load();
                    const auto oldPacket=link.campaign;
                    const bool live=link.live;
                    areaId=0x601;
                    link.live=true;
                    link.last=link.campaignAt=Clock::now();
                    link.campaign.next=0;
                    link.campaign.returning=DockRequest;
                    ++link.campaign.progress.attempt;
                    slot=1;
                    assert(dockScene()==0);
                    --link.campaign.progress.attempt;
                    assert(dockScene()==DockRequest);
                    assert(!(dockScene(DockReady)&DockStart));
                    link.campaign.returning|=DockReady;
                    assert(dockScene()&DockStart);
                    link.campaign.returning|=DockSkip;
                    assert(dockScene()&DockSkip);
                    slot=oldSlot;
                    dockFlags=0;
                    link.campaign.returning=DockRequest|DockStart|DockDone;
                    assert(dockScene()==DockDone && !dockFlags);
                    link.campaign=oldPacket;
                    link.live=live;
                    areaId=oldArea;
                    puts("PASS Dockyard camera ready barrier, skip, stale attempt and completed scene");
                }
                link.campaign.next=Failed;
                link.campaignAt=Clock::now();
                assert(hostFailed());
                reportMissionFailure();
                assert(hostRetry()==Retry::None);
                link.campaign.returning=unsigned(Retry::Restart);
                assert(hostRetry(false)==Retry::Restart && pendingRetry()==Retry::None);
                assert(hostRetry()==Retry::Restart && hostRetry()==Retry::None);
                assert(pendingRetry()==Retry::Restart);
                retryApplied=false;
                link.campaign.returning=8u|unsigned(Retry::Continue);
                link.campaign.next=0;
                assert(hostRetry()==Retry::None);
                ++link.campaign.progress.attempt;
                missionFailed=false;
                assert(hostFailed());
                link.campaign.returning=8u;
                assert(!hostFailed());
                link.campaign.returning=8u|unsigned(Retry::Continue);
                reportMissionFailure();
                assert(hostRetry()==Retry::Continue && hostRetry()==Retry::None);
                assert(pendingRetry()==Retry::Continue);
                --link.campaign.progress.attempt;
                link.campaign.next=Failed;
                link.campaign.returning=0;
                retryApplied=missionFailed=false;
                puts("PASS host restart, delayed checkpoint continue and duplicate retry rejection");
                ++progress.attempt;
                assert(!hostFailed());
                progress={};
                Pose dead{};
                dead.equipped=(123u<<8)|Fallen|Reloading;
                assert(incarnation(dead)==123);
                puts("PASS mission failure scoped to current attempt and stable seat identity on death");
                link.campaign={};
                link.campaignAt={};
                puts("PASS late join, seat reclaim, stale offer rejection and mission handoff");
                auto now=Clock::now();
                link.frame=now;
                lastPlay=now.time_since_epoch().count();
                link.seen=link.last=now-std::chrono::seconds(4);
                assert(!poll().offlineSeconds); // never connected
                link.wasPlaying=true;
                link.heartbeat=link.next=now+std::chrono::seconds(1);
                link.probes=3;
                auto lost=poll();
                assert(lost.offlineSeconds>=4 && lost.probes==3 && lost.slot==2 && !lost.hosting);
                retryHost();
                assert(link.heartbeat==Clock::time_point{} && link.next==Clock::time_point{});
                link.last=link.seen=Clock::now();
                assert(!poll().offlineSeconds && poll().connected);
                link.wasPlaying=false;
                lastPlay=0;
                puts("PASS reconnect panel timeout, manual retry and recovery");
                link.encounterAt=Clock::now();
                auto& entry=link.incomingEncounters.entries[7];
                entry={0x1238b8b2,0x1238b273,0,0x72ae3918};
                Encounter current{};
                assert(encounter(entry.node,current));
                assert(current.spawn==0x1238b273 && current.spawnHigh==0x72ae3918);
                entry={0x1238b8b2,0x1238b26e,1,0x72ae3918};
                assert(encounter(entry.node,current));
                assert(current.spawn==0x1238b26e && current.wave==1);
                auto& earlier=link.incomingEncounters.entries[9];
                earlier=entry; earlier.wave=0;
                assert(encounter(entry.node,current,[](const Encounter& e){return e.wave==0;}));
                assert(current.spawn==earlier.spawn && current.wave==0);
                assert(encounter(entry.node,current,[](const Encounter& e){return e.wave==2;}));
                assert(!current.spawn);
                earlier={};
                puts("PASS overlapping live waves in reverse order and absent exact wave");
                link.encounterAt-=std::chrono::seconds(1);
                assert(!encounter(entry.node,current));
                entry={};
                owner=previous;
                puts("PASS scripted spawn ID, replacement wave and stale roster");
            }
            roster[0]=roster[2]=roster[3]=sample;
            roster[0].trigger=Safe;
            roster[2].trigger=Down;
            Pose chosen{};
            assert(nextLiving(2,chosen)==4);
            limit=1;used=1;
            beginJoinOrbit(4);
            assert(spectating() && !selfOrbit() && canRespawn());
            confirmRespawn(true);
            assert(!respawnReady(0,4)); // held during load
            confirmRespawn(false);
            confirmRespawn(true);
            cyclePlayer(false,true);
            assert(watching()==1 && !respawnReady(0,1));
            cyclePlayer(false,false);
            confirmRespawn(false);
            confirmRespawn(true);
            assert(!respawnReady(0,0)); // no longer safe
            confirmRespawn(false);
            assert(!respawnReady(0,1));
            confirmRespawn(true);
            assert(respawnReady(0,1));
            usedRespawn();
            setWatch(0);
            assert(used==1 && !canRespawn() && !joiningInOrbit());
            limit=used=0;
            puts("PASS free join orbit, cycle, held input, unsafe target and unchanged respawn budget");
            setWatch(4);
            confirmRespawn(false);
            assert(!respawnReady(5,0) && selfOrbit());
            cyclePlayer(false,true);
            assert(watching()==4);
            cyclePlayer(false,false);
            assert(!respawnReady(3,0) && selfOrbit());
            assert(!respawnReady(2,0) && !selfOrbit());
            confirmRespawn(true);
            assert(!respawnReady(0,4));
            confirmRespawn(true);
            assert(!respawnReady(0,4));
            confirmRespawn(false);
            confirmRespawn(true);
            assert(respawnReady(0,4));
            assert(!respawnReady(0,4));
            confirmRespawn(false);
            confirmRespawn(true);
            cyclePlayer(false,true);
            assert(watching()==1);
            assert(!respawnReady(0,1));
            cyclePlayer(false,true);
            assert(watching()==1);
            cyclePlayer(false,false);
            cyclePlayer(false,true);
            assert(watching()==4);
            roster[2].trigger=0; // P2 watches three living seats
            cyclePlayer(true,false);
            assert(watching()==3);
            cyclePlayer(true,false);
            assert(watching()==3);
            cyclePlayer(false,false);
            cyclePlayer(true,false);
            assert(watching()==1);
            cyclePlayer(false,false);
            cyclePlayer(true,false);
            assert(watching()==4);
            cyclePlayer(true,true);
            cyclePlayer(false,true);
            assert(watching()==4);
            cyclePlayer(false,false);
            cyclePlayer(false,true);
            assert(watching()==1);
            roster[2].trigger=Down;
            cyclePlayer(true,false);
            assert(watching()==4);
            cyclePlayer(false,false);
            assert(nextLiving(2,chosen,true)==1);
            roster[0].equipped|=Fallen;
            roster[3].equipped|=Fallen;
            assert(!nextLiving(2,chosen) && !nextLiving(2,chosen,true));
            setPausePage(true);
            assert(pausePage());
            originalPause(true);
            assert(originalPause());
            setPausePage(false);
            originalPause(false);
            assert(!pausePage() && !originalPause());
            setPausePage(true);
            puts("PASS native pause state");
            char receipt[32]{};
            collectibleProgress(2,1,22);
            collectibleProgress(16,2,1);
            assert(!collectibleNotice(receipt));
            collectibleProgress(16,1,1);
            collectibleProgress(8,1,5);
            assert(collectibleNotice(receipt) && !std::strcmp(receipt,"RECON  1/1"));
            puts("PASS collectible notice filtering and queue order");
            assert(!respawnReady(0,4));
            requestRespawn();
            setEndScreen(true);
            assert(!watching() && !pausePage() && !respawnReady(0,4));
            setPausePage(true);
            confirmRespawn(false);
            confirmRespawn(true);
            assert(!pausePage() && !respawnReady(0,4));
            setEndScreen(false);
            assert(!respawnReady(0,4));
            roster[0].equipped&=~Fallen;
            roster[3].equipped&=~Fallen;
            assert(nextLiving(2,chosen,true)==1);
            puts("PASS squad wipe cancels pending respawn and menu input");
            links[0]->last-=std::chrono::milliseconds(400);
            assert(!nextLiving(2,chosen,true));
            leave();
            assert(watching()==0);
            puts("PASS spectator cycle, dead seat skip, directional input edges and stale safety");
        }
        for(int hz:{30,60,120}) {
            SoldierMotion view;
            Pose input=sample;
            auto t=Clock::now();
            auto step=std::chrono::microseconds(1000000/hz);
            float raw=0,filtered=0;
            for(int i=0;i<hz;i++) {
                float prev=input.eye[0],shown=view.shown.eye[0];
                input.eye[0]=4.f*(i-i%2)/hz;
                input.shots=i;
                view.advance(input,t+=step);
                assert(view.shown.shots==unsigned(i));
                if(i>hz/2) {
                    raw+=std::abs((input.eye[0]-prev)*hz-4.f);
                    filtered+=std::abs((view.shown.eye[0]-shown)*hz-4.f);
                }
            }
            assert(filtered<raw*.45f);
            for(int i=0;i<hz/2;i++) view.advance(input,t+=step);
            assert(view.shown.eye[0]==input.eye[0] && std::abs(view.velocity[0])<.01f);
            input.eye[0]+=30;
            input.aim[2]=-1;
            view.advance(input,t+=step);
            assert(view.shown.eye[0]==input.eye[0] && view.velocity[0]==0);
            view.advance({},t+=step);
            assert(!valid(view.shown));
        }
        puts("PASS motion jitter, stop, teleport and disconnect at 30/60/120 Hz");
        for (bool buffered:{false,true}) {
            SoldierMotion view;
            Pose p=sample;
            p.aim[0]=.6f; p.aim[2]=.8f;
            auto t=Clock::now();
            for(unsigned i=0;i<160;i++) {
                float lean=std::clamp((float(i)-40)/18.f,-1.f,1.f);
                if(i>100) lean=0;
                Pose packet=p;
                packet.trigger=Safe|Crouch|1u|(480u<<4);
                Stance{lean,0,1}.write(packet);
                assert(valid(packet) && eyeDrop(packet)==480 && (packet.trigger&15)==13);
                assert(std::abs(stance(packet).lean-lean)<.004f && stance(packet).aim==1);
                shiftLean(packet,1);
                view.advance(packet,t+=std::chrono::milliseconds(16),buffered?1000+16*i:0);
                assert(std::hypot(view.velocity[0],view.velocity[2])<.01f);
                Pose root=view.shown;
                shiftLean(root,-1);
                assert(std::abs(root.eye[0]-p.eye[0])<.001f && std::abs(root.eye[2]-p.eye[2])<.001f);
            }
            Stance{0,1,0}.write(p);
            assert(stance(p).carry==1 && stance(p).aim==0 && valid(p));
            p.trigger|=601u<<4;
            assert(!valid(p));
        }
        puts("PASS lean keeps feet still with live and buffered poses, ADS and sprint preserve status bits");
        for(int hz:{30,60,120}){
            SoldierMotion original,buffered;
            Pose p=sample;
            auto start=Clock::now();
            unsigned received=0,seed=482;
            float prior[2]{},err[2]{};
            int arrivals[360]{};
            for(int i=0;i<360;i++){
                seed=1664525u*seed+1013904223u;
                // 75 ms each way, +/-25 ms jitter and 5% packet loss.
                arrivals[i]=seed%20==0?99999:i*1000/30+75+int((seed>>10)%51)-25;
            }
            for(int f=0;f<hz*12;f++){
                int ms=f*1000/hz;
                for(unsigned j=received+1;j<360;j++)if(arrivals[j]<=ms) received=j;
                p.eye[0]=4.f*(received*1000/30)/1000.f;
                p.shots=received;
                auto now=start+std::chrono::microseconds(f*1000000/hz);
                original.advance(p,now);
                buffered.advance(p,now,0xfffff000u+received*1000/30);
                assert(buffered.shown.shots==received);
                for(int k=0;k<2;k++){
                    float x=(k?buffered:original).shown.eye[0];
                    if(f>hz)err[k]+=std::abs((x-prior[k])*hz-4.f);
                    prior[k]=x;
                }
            }
            printf("150ms %dHz mean speed error %.3f -> %.3f m/s\n",hz,err[0]/(11*hz),err[1]/(11*hz));
            assert(err[1]<err[0]*.7f);
            for(int f=0;f<hz;f++) buffered.advance(p,buffered.last+std::chrono::microseconds(1000000/hz),0xfffff000u+received*1000/30);
            assert(buffered.shown.eye[0]==p.eye[0]);
            p.eye[0]+=20;
            buffered.advance(p,buffered.last+std::chrono::milliseconds(17),10000);
            assert(buffered.shown.eye[0]==p.eye[0] && buffered.velocity[0]==0);
        }
        puts("PASS timed squadmate movement with jitter, loss and clock wrap");
        ammo(14, 15);
        assert(shots == 1 && magazine == 15);
        animation(4, true);
        animation(4, true);
        animation(3, false);
        assert(fireStarts == 1);
        animation(4, true);
        assert(fireStarts == 2);
        Link other(htonl(INADDR_LOOPBACK), 42910, 42911, 123);
        auto now = Clock::now();
        auto inject = [&](Packet p) {
            other.transmit(&p,sizeof(p));
            Sleep(10);
            l.tick(sample, now);
        };
        Packet p{0x344e4c42, 123, 5, sample};
        for(unsigned i=0;i<EnemyCount;i++) p.combat.enemies[i]={i+1,{1,2,3},99};
        inject(p);
        for(unsigned i=0;i<EnemyCount;i++) assert(l.combat.enemies[i].key==i+1);
        assert(l.received == 5);
        Cast poses{0x414b4c42,123,1};
        MotionPacket movement{0x384b4c42,123,1};
        FightPacket targets{0x374b4c42,123,1};
        for(unsigned i=0;i<EnemyCount;i++) {
            poses.actors[i]={i+1,88,1,"SH_AR_S_001","SH_AR_S_002"};
            movement.states[i]={i+1,1,2,3,4,{1,2,3},1};
            targets.data.aim[i]={i+1,3,4,5};
        }
        other.transmit(&poses,sizeof(poses));
        other.transmit(&movement,sizeof(movement));
        other.transmit(&targets,sizeof(targets));
        Sleep(10);
        l.tick(sample,now);
        assert(!std::memcmp(&l.roster,&poses,sizeof(poses)));
        assert(!std::memcmp(&l.movement,&movement,sizeof(movement)));
        assert(!std::memcmp(&l.incoming,&targets.data,sizeof(targets.data)));
        l.fightAt={};
        puts("PASS 64 enemy records, animations, motion and targeting over UDP");
        p.sequence = 4;
        inject(p);
        assert(l.received == 5);
        p.sequence = 6;
        p.room = 1;
        inject(p);
        assert(l.received == 5);
        p.room = 123;
        p.pose.eye[0] = NAN;
        inject(p);
        assert(l.received == 5 && !l.active(now + std::chrono::seconds(3)));
        float id[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
        Marker m{};
        float eye[] = {.5f, .5f, 0};
        assert(project(eye, id, id, m) && m.x == .75f && m.y == .25f);
        float behind[16] = {};
        behind[15] = -1;
        assert(!project(eye, id, behind, m));
        puts("PASS filtering, timeout, projection");
        useAlly(true);
        // Withhold all snapshots for half a second, across a ring wrap.
        float aimPoint[3]={-34.25f,1.2f,41.f};
        for(unsigned i=1;i<=VolleyCount+7;i++) assert(enemyShot(100+i%3,2,aimPoint)==i);
        auto burst=Clock::now();
        other.tick(sample,burst+std::chrono::milliseconds(500));
        Sleep(10);
        l.tick(sample,burst+std::chrono::milliseconds(510));
        for(unsigned i=8;i<=VolleyCount+7;i++) {
            auto replay=l.incoming.shots[i%VolleyCount];
            assert(replay.aim[0]==-34.25f && replay.aim[1]==1.2f && replay.aim[2]==41.f);
            assert(replay.id==i && replay.key==100+i%3);
        }
        other.tick(sample,burst+std::chrono::milliseconds(800));
        Sleep(10);
        l.tick(sample,burst+std::chrono::milliseconds(810));
        for(auto replay:l.incoming.shots) assert(!replay.id);
        puts("PASS enemy burst recovery after 500 ms and stale shot expiry");
        leave();
        for(auto bad:{"","1.2.3","256.1.1.1","0.0.0.0","224.1.2.3","255.255.255.255","1.2.3.4:80"})
            assert(!directLan(bad));
        assert(directLan("192.168.0.1"));
        closeLanList();
        assert(!browser.target);
        assert(begin(true,0,765,2,Route::Lan,2,3));
        std::string status;
        {
            assert(browser.open());
            sockaddr_in addr{};addr.sin_family=AF_INET;addr.sin_addr.s_addr=htonl(INADDR_LOOPBACK);
            assert(bind(browser.sock,(sockaddr*)&addr,sizeof(addr))==0);
            int len=sizeof(addr);
            assert(getsockname(browser.sock,(sockaddr*)&addr,&len)==0);
            browser.sent=Clock::now();
            browser.next=browser.sent+std::chrono::seconds(5);
            for(unsigned flags=0;flags<32;flags++){
                if(friendlyFire()!=bool(flags&1)) toggleFriendlyFire();
                if(silverWeapons()!=bool(flags&2)) toggleSilverWeapons();
                for(auto rule:{Ads,Lean,Sprint}) if(allowed(rule)!=bool((flags>>2)&rule)) toggleMovement(rule);
                LanMessage query{LanList,browser.nonce};
                query.build=coopbuild::id;query.probe=++browser.probe;
                Packet packet{};
                std::memcpy(&packet,&query,sizeof(query));
                // Simulate normal browser polling without bursting through discovery throttling.
                answerLan(links[0]->sock,addr,packet,Clock::now()+std::chrono::seconds(flags));
                Sleep(10);
                auto& games=pollLan(status);
                assert(games.size()==1 && games.front().compatible);
                assert(games.front().silver==bool(flags&2) && games.front().fire==(flags&1));
                assert(games.front().movement==(flags>>2));
            }
            toggleFriendlyFire();toggleSilverWeapons();
            for(auto rule:{Ads,Lean,Sprint}) toggleMovement(rule);
            closeLanList();
            discovery={};
            puts("PASS LAN browser shows all 32 combinations of friendly fire, silver weapons, ADS, lean and sprint");
        }
        for(uint32_t build:{0u,coopbuild::id^1u}){
            assert(directLan("127.0.0.1"));
            assert(browser.open());
            sockaddr_in addr{};addr.sin_family=AF_INET;addr.sin_addr.s_addr=htonl(INADDR_LOOPBACK);
            assert(bind(browser.sock,(sockaddr*)&addr,sizeof(addr))==0);
            int len=sizeof(addr);
            assert(getsockname(browser.sock,(sockaddr*)&addr,&len)==0);
            browser.next=Clock::now()+std::chrono::seconds(1);
            LanMessage reply{LanReply,browser.nonce,765,0,1,0,0,0,browser.probe,2,3};
            reply.build=build;
            assert(sendto(links[0]->sock,(char*)&reply,sizeof(reply),0,(sockaddr*)&addr,len)==sizeof(reply));
            Sleep(10);
            pollLan(status);
            assert(status==coopbuild::warning && !browser.target && slot==1);
            assert(sendto(links[0]->sock,(char*)&reply,sizeof(reply),0,(sockaddr*)&addr,len)==sizeof(reply));
            Sleep(10);
            auto& games=pollLan(status);
            assert(games.size()==1 && !games.front().compatible);
            LanMessage req{LanReserve,browser.nonce,765};
            req.build=build;req.probe=browser.probe;
            Packet packet{};
            std::memcpy(&packet,&req,sizeof(req));
            answerLan(links[0]->sock,addr,packet,Clock::now());
            assert(holds[0].until<=Clock::now());
            closeLanList();
        }
        puts("PASS LAN and direct IP reject legacy and mismatched builds before reservation");
        assert(directLan("127.0.0.1"));
        status.clear();
        // Alternate the real host and browser on loopback until the guest takes its seat.
        for(int i=0;i<80;i++){
            slot=0;
            pollLan(status);
            if(slot==2)break;
            slot=1;
            links[0]->tick({},Clock::now());
            Sleep(5);
        }
        assert(slot==2 && links[0]->room==765 && difficulty()==2 && playerLimit()==3);
        assert(!browser.target && browser.sock==INVALID_SOCKET);
        leave();
        puts("PASS direct LAN IPv4 validation, room discovery, seat assignment and cleanup");
        return 0;
    }
    useAlly(true);
    resetPickups();
    for(unsigned i=1;i<=96;i++) {
        consume((host?100:200)+i);
        consume((host?100:200)+i);
    }
    for(unsigned i=0;i<544;i++) {
        damageProp({i+1,i%4,(host==bool(i%2))?12.f:20.f});
        damageProp({i+1,i%4,100.f});
    }
    if(!host) damageProp({900,0xffffffff,0,0,4});
    reportDeath({101,0,{4,5,6}});
    bool collected[96]{};
    auto start = Clock::now();
    while (Clock::now() - start < std::chrono::seconds(3)) {
        fire({0,host?3u:4u,{1,2,3},{0,0,1},60,144});
        publishMotion(31,{99,10,60,-12,4,{0,0,1},1});
        publishIntent(31,{99,host?2u:1u,60,-12});
        enemyShot(99);
        reportBlast({0,host?13u:2u,{1,2,3},{0,1,0},1.5f,150,0,0,1});

        publishEnemy(31,{99,{1,2,3},host?85.f:45.f});
        l.tick(sample, Clock::now());
        for(auto key:l.combat.consumed) {
            if(!key) continue;
            unsigned index=key-(host?201:101);
            assert(index<96);
            collected[index]=true;
        }
        Sleep(1);
    }
    for(unsigned i=0;i<96;i++) {
        assert(collected[i]);
        assert(coop::collected((host?201:101)+i));
    }
    assert(pickupCount==96);
    auto motion=l.movement.states[31];
    if(host) assert(!motion.key);
    else assert(motion.key==99 && motion.speed==4 && motion.dir[2]==1 && motion.stance==1 && motion.pitch==-12);
    assert(l.incoming.aim[31].target==(host?1u:2u));
    assert(l.incoming.shots[0].key==99 && l.incoming.shots[0].id);
    for(unsigned i=0;i<544;i++) {
        auto& part=worldProps.items[i];
        assert(part.key==i+1 && part.part==i%4 && part.health==12.f);
    }
    assert(worldProps.count==545 && worldProps.items[544].key==900 && worldProps.items[544].transition==4);
    assert(l.incoming.dead[0].key==101 && l.incoming.dead[0].id);
    assert(l.receivedBlasts.events[0].kind==(host?2u:13u));
    for(auto& b:l.receivedBlasts.events)
        assert(b.id && b.damage==150 && b.radius==1.5f && b.direction[1]==1 && b.area==1);
    auto enemy=l.combat.enemies[31];
    assert(enemy.key==99 && enemy.health==(host?45.f:85.f));
    auto shot=l.combat.rounds[0];
    assert(shot.id && shot.weapon==(host?4u:3u) && shot.origin[2]==3 && shot.range==144);
    printf("sent %u last peer sequence %u\n", l.seq, l.received);
    assert(l.received > 100 && l.remote.eye[0] == (host ? 2.f : 1.f) && l.remote.aim[2] == 1 &&
           l.remote.trigger == !host && l.remote.shots == (host ? 7 : 3) && l.remote.magazine == (host ? 8 : 12));
}
