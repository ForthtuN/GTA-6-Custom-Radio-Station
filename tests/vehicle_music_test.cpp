#include "../src/vehicle_music.hpp"
#include <cassert>
int main(){
 ExitGesture e;
 assert(e.update(100,true,true,true,true));
 assert(!e.update(651,false,false,false,false) && !e.playing);
 assert(!e.update(700,true,false,false,false));
 e.update(900,true,true,true,true);
 assert(e.update(1150,true,false,false,false) && e.playing);
 assert(e.update(6000,false,false,false,false) && e.playing);
 assert(!e.update(6100,false,true,true,true) && !e.playing);
 e.update(6200,true,true,false,true);
 e.update(6400,true,true,false,true);
 assert(e.update(8000,false,false,false,false) && e.playing);
 e.update(9000,true,true,true,true);
 e.update(9250,true,true,false,true);
 assert(!e.update(13000,false,false,false,false));
 VehicleMusic v;
 v.enter(false);assert(!v.follow(9,true));
 v.enter(true);assert(v.follow(0,false));assert(v.follow(0xffffffff,true));
 assert(v.follow(10,true));assert(v.follow(10,true));
 assert(!v.follow(20,true));assert(!v.follow(10,true));
 v.enter(true);assert(v.follow(20,true));assert(!v.follow(20,false));
 v.enter(false);assert(!v.follow(20,true));
 v.enter(true);assert(v.follow(30,true));
}
