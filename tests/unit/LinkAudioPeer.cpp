// A Link Audio peer for tests in other processes:
// link_audio_peer --send <channel name> <seconds>
#include "LinkAudioPeer.hpp"

#include <cstdlib>
#include <string_view>

int main(int argc, char** argv)
{
  if(argc == 4 && std::string_view{argv[1]} == "--send")
    return link_audio_peer::sender(argv[2], std::atoi(argv[3]));
  return 2;
}
