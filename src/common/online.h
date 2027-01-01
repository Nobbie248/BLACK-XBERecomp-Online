#pragma once
#include <string>
namespace online {
// Set before the first online request if the matching SDK could not be installed.
void runtimeFailed();
bool configured();
void start(bool host,unsigned seat);
void stop();
// Returns the local seat after an EOS ownership change, once per change.
unsigned takeOwnerChange();
void banSeat(unsigned seat);
bool promoteSeat(unsigned seat);
bool promotionFailed();
bool kicked();
bool active();
unsigned memberMask();
void send(unsigned seat, const void* data, unsigned size);
int receive(unsigned seat, void* data, unsigned size);
std::string status(),connection();
}

#include <vector>
namespace online {
struct Listing {std::string id,name,map; unsigned count,respawns,fire,ping,difficulty=1,capacity=4; bool compatible=true,silver=false; unsigned movement=0;};
struct Directory {
    std::vector<Listing> rows;
    std::string message,code;
    unsigned room=0,seat=0;
    bool busy=false;
};
Directory directory();
void browse();
void publish(std::string name,bool hidden,unsigned map,unsigned skill,unsigned seats);
void joinRoom(std::string id,bool byCode);
void cancelRoom();
void updateLobby(unsigned map,unsigned respawns,bool fire,bool silver,unsigned movement,unsigned skill);
void updatePing(unsigned ping);
}
