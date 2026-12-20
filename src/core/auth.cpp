#include "auth.hpp"

#include <cstdio>
#include <fstream>
#include <stdexcept>

#include "../../vendor/json.hpp"

using nlohmann::json;

namespace gnx {

namespace {

// Public client id used by open xCloud clients for the device-code flow.
constexpr const char* kClientId = "1f907974-e22b-4810-a9de-d9647380c97e";
constexpr const char* kScope = "xboxlive.signin openid profile offline_access";
constexpr const char* kDeviceCodeUrl =
    "https://login.microsoftonline.com/consumers/oauth2/v2.0/devicecode";
constexpr const char* kTokenUrl =
    "https://login.microsoftonline.com/consumers/oauth2/v2.0/token";

json parse_json(const HttpResponse& response, const char* label) {
    json parsed = json::parse(response.body, nullptr, false);
    if (parsed.is_discarded())
        throw std::runtime_error(std::string(label) + ": invalid JSON: " +
                                 response.body.substr(0, 300));
    return parsed;
}

json expect_ok(const HttpResponse& response, const char* label) {
    if (!response.ok())
        throw std::runtime_error(std::string(label) + " failed with HTTP " +
                                 std::to_string(response.status) + ": " +
                                 response.body.substr(0, 300));
    return parse_json(response, label);
}

const std::vector<std::string> kFormHeaders = {
    "Content-Type: application/x-www-form-urlencoded"};
const std::vector<std::string> kXblHeaders = {
    "Content-Type: application/json", "x-xbl-contract-version: 1"};

}  // namespace

XboxAuth::XboxAuth(std::string token_store_path)
    : store_path_(std::move(token_store_path)) {
    load_refresh_token();
}

void XboxAuth::logout() {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    forget_streaming_credentials();
    has_login_ = false;
    refresh_token_.clear();
    xbox_live_ = {};
    std::remove(store_path_.c_str());
}

void XboxAuth::set_token_store(std::string path) {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    forget_streaming_credentials();
    has_login_ = false;
    store_path_ = std::move(path);
    refresh_token_.clear();
    xbox_live_ = {};
    load_refresh_token();
}

void XboxAuth::save_refresh_token(const std::string& token) {
    refresh_token_ = token;
    has_login_ = !token.empty();
    std::ofstream out(store_path_, std::ios::trunc);
    out << json{{"refresh_token", token}}.dump(2);
}

void XboxAuth::load_refresh_token() {
    std::ifstream in(store_path_);
    if (!in) return;
    json data = json::parse(in, nullptr, false);
    if (!data.is_discarded())
        refresh_token_ = data.value("refresh_token", "");
    has_login_ = !refresh_token_.empty();
}

DeviceCode XboxAuth::request_device_code() {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    std::string body = std::string("client_id=") + kClientId +
                       "&scope=" + Http::urlencode(kScope);
    json response =
        expect_ok(http_.post(kDeviceCodeUrl, body, kFormHeaders), "device code");

    DeviceCode code;
    code.user_code = response.at("user_code");
    code.device_code = response.at("device_code");
    code.verification_uri = response.at("verification_uri");
    // Entra returns verification_uri_complete only for tenants that opt in;
    // the consumers endpoint does not, so build it the documented way. The
    // separator the UI adds to the code is not part of it.
    code.verification_uri_complete =
        response.value("verification_uri_complete", "");
    if (code.verification_uri_complete.empty()) {
        std::string bare;
        for (char c : code.user_code)
            if (c != '-' && c != ' ') bare += c;
        code.verification_uri_complete =
            code.verification_uri + "?otc=" + Http::urlencode(bare);
    }
    code.message = response.value("message", "");
    code.interval_secs = response.value("interval", 5);
    code.expires_in_secs = response.value("expires_in", 900);
    return code;
}

PollResult XboxAuth::poll_device_code(const DeviceCode& code) {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    std::string body =
        std::string(
            "grant_type=urn:ietf:params:oauth:grant-type:device_code") +
        "&client_id=" + kClientId + "&device_code=" + code.device_code;
    HttpResponse response = http_.post(kTokenUrl, body, kFormHeaders);

    if (!response.ok()) {
        json error = parse_json(response, "device code poll");
        std::string kind = error.value("error", "");
        if (kind == "authorization_pending" || kind == "slow_down")
            return PollResult::Pending;
        if (kind == "expired_token" || kind == "bad_verification_code")
            return PollResult::Expired;
        throw std::runtime_error("device code poll rejected: " +
                                 error.value("error_description", kind));
    }

    json token = parse_json(response, "device code poll");
    save_refresh_token(token.at("refresh_token"));
    return PollResult::Authorized;
}

std::string XboxAuth::refresh_user_token() {
    if (refresh_token_.empty())
        throw std::runtime_error("not signed in — run login first");

    std::string body = std::string("client_id=") + kClientId +
                       "&grant_type=refresh_token&refresh_token=" +
                       refresh_token_ + "&scope=" + Http::urlencode(kScope);
    HttpResponse response = http_.post(kTokenUrl, body, kFormHeaders);
    if (!response.ok()) {
        json error = parse_json(response, "token refresh");
        if (error.value("error", "") == "invalid_grant") {
            logout();
            throw std::runtime_error(
                "saved login expired; please sign in again");
        }
        throw std::runtime_error("token refresh failed: " +
                                 response.body.substr(0, 300));
    }

    json token = parse_json(response, "token refresh");
    save_refresh_token(token.at("refresh_token"));
    return token.at("access_token");
}

std::string XboxAuth::xsts_user_authenticate(const std::string& access_token) {
    json body = {
        {"Properties",
         {{"AuthMethod", "RPS"},
          {"RpsTicket", "d=" + access_token},
          {"SiteName", "user.auth.xboxlive.com"}}},
        {"RelyingParty", "http://auth.xboxlive.com"},
        {"TokenType", "JWT"},
    };
    json response = expect_ok(
        http_.post("https://user.auth.xboxlive.com/user/authenticate",
                   body.dump(), kXblHeaders),
        "XSTS user authenticate");
    return response.at("Token");
}

XboxAuth::XstsToken XboxAuth::xsts_authorize(
    const std::string& user_token, const std::string& relying_party) {
    json body = {
        {"Properties",
         {{"SandboxId", "RETAIL"}, {"UserTokens", {user_token}}}},
        {"RelyingParty", relying_party},
        {"TokenType", "JWT"},
    };
    json response = expect_ok(
        http_.post("https://xsts.auth.xboxlive.com/xsts/authorize",
                   body.dump(), kXblHeaders),
        "XSTS authorize");

    XstsToken out;
    out.token = response.at("Token");
    if (response.contains("DisplayClaims")) {
        const json xui = response["DisplayClaims"].value("xui", json::array());
        if (!xui.empty()) {
            out.uhs = xui.front().value("uhs", "");
            out.xuid = xui.front().value("xid", "");
        }
    }
    return out;
}

EndpointCredentials XboxAuth::streaming_login(const std::string& gssv_token,
                                              const std::string& offering) {
    json body = {{"token", gssv_token}, {"offeringId", offering}};
    const HttpResponse answer =
        http_.post("https://" + offering +
                       ".gssv-play-prod.xboxlive.com/v2/login/user",
                   body.dump(),
                   {"Content-Type: application/json",
                    "x-gssv-client: XboxComBrowser"});
    json response = expect_ok(answer, ("streaming login " + offering).c_str());

    EndpointCredentials credentials;
    credentials.token = response.at("gsToken");
    credentials.servers = parse_servers(answer.body);
    if (!choose_server(credentials.servers, ""))
        throw std::runtime_error("streaming login " + offering +
                                 ": no default region");
    return credentials;
}

StreamingCredentials XboxAuth::fetch_streaming_credentials(int max_age) {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    // Each offering has its own hosts under the same names.
    auto with_server = [this](StreamingCredentials credentials) {
        auto choose = [](EndpointCredentials& one, const std::string& wanted) {
            if (const CloudServer* server = choose_server(one.servers, wanted)) {
                one.host = server->host;
                one.server = server->name;
            }
        };
        choose(credentials.home, "");
        choose(credentials.cloud, server_);
        if (credentials.cloud_f2p) choose(*credentials.cloud_f2p, server_);
        return credentials;
    };
    unsigned turn;
    {
        std::lock_guard<std::mutex> kept_lock(kept_mutex_);
        const std::time_t age = std::time(nullptr) - kept_at_;
        if (kept_ && age >= 0 && age < max_age) return with_server(*kept_);
        turn = kept_turn_;
    }
    std::string access_token = refresh_user_token();
    std::string user_token = xsts_user_authenticate(access_token);
    const std::string gssv_token =
        xsts_authorize(user_token, "http://gssv.xboxlive.com/").token;

    StreamingCredentials credentials;
    try {
        credentials.home = streaming_login(gssv_token, "xhome");
    } catch (const std::exception& error) {
        // No console attached to the account — cloud-only is fine. Keep the
        // reason: it is the only explanation available if the user then tries
        // to stream from a console anyway.
        credentials.home_error = error.what();
    }
    credentials.cloud = streaming_login(gssv_token, "xgpuweb");
    try {
        credentials.cloud_f2p = streaming_login(gssv_token, "xgpuwebf2p");
    } catch (const std::exception&) {
        credentials.cloud_f2p = std::nullopt;
    }
    std::lock_guard<std::mutex> kept_lock(kept_mutex_);
    if (turn == kept_turn_) {
        kept_ = credentials;
        kept_at_ = std::time(nullptr);
    }
    return with_server(std::move(credentials));
}

void XboxAuth::forget_streaming_credentials() {
    std::lock_guard<std::mutex> lock(kept_mutex_);
    kept_.reset();
    ++kept_turn_;
}

void XboxAuth::set_server(const std::string& name) {
    std::lock_guard<std::mutex> lock(kept_mutex_);
    server_ = name;
}

std::string XboxAuth::fetch_passport_token() {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    refresh_user_token();
    if (refresh_token_.empty())
        throw std::runtime_error("not signed in");
    std::string body =
        std::string("client_id=") + kClientId +
        "&scope=service::http://Passport.NET/purpose::"
        "PURPOSE_XBOX_CLOUD_CONSOLE_TRANSFER_TOKEN"
        "&grant_type=refresh_token&refresh_token=" + refresh_token_;
    json response =
        expect_ok(http_.post("https://login.live.com/oauth20_token.srf", body,
                             kFormHeaders),
                  "passport token");
    return response.at("access_token");
}

XboxProfile XboxAuth::fetch_profile() {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    std::string access_token = refresh_user_token();
    std::string user_token = xsts_user_authenticate(access_token);
    const XstsToken xbl = xsts_authorize(user_token, "http://xboxlive.com");
    xbox_live_ = {"XBL3.0 x=" + xbl.uhs + ";" + xbl.token, xbl.xuid};

    json response = expect_ok(
        http_.get("https://profile.xboxlive.com/users/me/profile/settings"
                  "?settings=GameDisplayPicRaw,Gamertag,Gamerscore",
                  {"x-xbl-contract-version: 3",
                   "Authorization: " + xbox_live_.authorization}),
        "profile");

    XboxProfile profile;
    for (const json& user :
         response.value("profileUsers", json::array())) {
        for (const json& setting : user.value("settings", json::array())) {
            std::string id = setting.value("id", "");
            std::string value = setting.value("value", "");
            if (id == "Gamertag") profile.gamertag = value;
            else if (id == "Gamerscore") profile.gamerscore = value;
            else if (id == "GameDisplayPicRaw") profile.avatar_url = value;
        }
    }
    return profile;
}

}  // namespace gnx
