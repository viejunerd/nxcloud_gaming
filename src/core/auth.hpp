#pragma once

#include <atomic>
#include <ctime>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

#include "cloud_servers.hpp"
#include "http.hpp"

namespace gnx {

struct DeviceCode {
    std::string user_code;
    std::string verification_uri;
    // verification_uri with the code already in it, for the sign-in QR: a
    // phone that scans it lands on the code screen with nothing to type.
    std::string verification_uri_complete;
    std::string message;
    std::string device_code;
    int interval_secs = 5;
    int expires_in_secs = 900;
};

enum class PollResult { Pending, Authorized, Expired };

struct EndpointCredentials {
    std::string host;   // e.g. https://uks.gssv-play-prod.xboxlive.com
    std::string token;  // gsToken bearer
    std::string server;                // the name of the one `host` is
    std::vector<CloudServer> servers;  // all there are: the token is good there
};

struct StreamingCredentials {
    EndpointCredentials home;
    // Why the xhome (remote play) login failed, if it did. An account with no
    // console attached is a normal case, so this is not an error by itself --
    // but starting a home stream without it never works, and the caller should
    // say so rather than build a request against an empty host.
    std::string home_error;
    EndpointCredentials cloud;
    std::optional<EndpointCredentials> cloud_f2p;
};

struct XboxProfile {
    std::string gamertag;
    std::string gamerscore;
    std::string avatar_url;
};

// What Xbox's own services (the profile, the achievements) want with a request.
struct XboxLiveToken {
    std::string authorization;  // the header's value; empty = there is none
    std::string xuid;           // the player's number
};

// Microsoft device-code OAuth + Xbox Live token chain + xCloud (GSSV) login.
// Mirrors the flow used by xbox.com/play and open clients (Greenlight, green-vita).
// Any thread may ask: the requests wait for one another.
class XboxAuth {
public:
    explicit XboxAuth(std::string token_store_path);

    bool has_saved_login() const { return has_login_; }
    void logout();

    // Point at a different token store and reload from it -- used to switch
    // between accounts without recreating the object (the streaming engine
    // holds a reference to it).
    void set_token_store(std::string path);

    DeviceCode request_device_code();
    PollResult poll_device_code(const DeviceCode& code);

    // When set, in-flight auth HTTP calls abort promptly once *flag becomes
    // true. Lets the sign-in worker unblock at shutdown (same contract as
    // Http::set_abort_flag).
    void set_abort_flag(std::atomic<bool>* flag) { http_.set_abort_flag(flag); }

    // Full chain: refresh -> XSTS user token -> XSTS gssv authorize ->
    // per-offering streaming logins (xhome, xgpuweb, xgpuwebf2p).
    // The last ones do if they are no older than `max_age` seconds: good for
    // some hours, and these are six requests one after another.
    StreamingCredentials fetch_streaming_credentials(int max_age = 600);
    // They did not work, or something they depend on is another now. Never
    // waits, nor does the next one.
    void forget_streaming_credentials();
    // Xbox's server to play in, by its name; "" for the one Xbox chooses. Also
    // when it has no such server.
    void set_server(const std::string& name);

    XboxProfile fetch_profile();
    // The one fetch_profile() got; good for some hours.
    const XboxLiveToken& xbox_live_token() const { return xbox_live_; }

    // Short-lived MSA token used by the session /connect handshake.
    std::string fetch_passport_token();

private:
    std::string refresh_user_token();  // returns MSA access token
    std::string xsts_user_authenticate(const std::string& access_token);
    struct XstsToken {
        std::string token, uhs, xuid;  // xuid: only for http://xboxlive.com
    };
    XstsToken xsts_authorize(const std::string& user_token,
                             const std::string& relying_party);
    EndpointCredentials streaming_login(const std::string& gssv_token,
                                        const std::string& offering);

    void save_refresh_token(const std::string& token);
    void load_refresh_token();

    std::recursive_mutex mutex_;  // of the requests and the tokens
    std::atomic<bool> has_login_{false};

    std::mutex kept_mutex_;  // of these: never held during a request
    std::optional<StreamingCredentials> kept_;
    std::time_t kept_at_ = 0;
    unsigned kept_turn_ = 0;  // what is on its way is of no use any more
    std::string server_;

    Http http_;
    std::string store_path_;
    std::string refresh_token_;
    XboxLiveToken xbox_live_;
};

}  // namespace gnx
