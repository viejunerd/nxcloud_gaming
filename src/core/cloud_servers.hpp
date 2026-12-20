// Xbox's servers: which ones an account may use, where they are, and how long
// the queue for a game is in them.
#pragma once

#include <string>
#include <vector>

namespace gnx {

class Http;

struct CloudServer {
    std::string name;  // Xbox's: "WestEurope"
    std::string host;  // "https://weu.core.gssv-play-prod.xboxlive.com"
    bool automatic = false;  // the one Xbox would choose
};

// Those in the answer to a streaming login; empty if it is not one.
std::vector<CloudServer> parse_servers(const std::string& body);

// The one called `wanted`, or the automatic one; null if there are none.
const CloudServer* choose_server(const std::vector<CloudServer>& servers,
                                 const std::string& wanted);

// Where one is. `country` is to be translated; both are empty for a server that
// is new to this app, which has nothing but its name.
struct ServerPlace {
    const char* place = "";
    const char* country = "";
};
ServerPlace server_place(const std::string& name);

// The seconds in front of a game, 0 for none, out of what the server says about
// it; -1 if it does not say.
int parse_queue(const std::string& body);
int fetch_queue(Http& http, const std::string& host, const std::string& token,
                const std::string& title_id);

}  // namespace gnx
