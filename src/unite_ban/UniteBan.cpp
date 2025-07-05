#include "unite_ban/UniteBan.h"
#include "ll/api/i18n/I18n.h"
#include <cpr/cpr.h>
#include <ll/api/coro/CoroTask.h>
#include <ll/api/coro/InterruptableSleep.h>
#include <ll/api/i18n/I18n.h>
#include <ll/api/memory/Hook.h>
#include <ll/api/mod/NativeMod.h>
#include <ll/api/service/Bedrock.h>
#include <ll/api/thread/ServerThreadExecutor.h>
#include <ll/api/thread/ThreadPoolExecutor.h>
#include <mc/certificates/WebToken.h>
#include <mc/deps/raknet/RakNet.h>
#include <mc/deps/raknet/RakPeer.h>
#include <mc/network/ConnectionRequest.h>
#include <mc/network/ServerNetworkHandler.h>
#include <nlohmann/json.hpp>

template <>
struct fmt::formatter<mce::UUID> : fmt::formatter<std::string> {
    template <class FormatContext>
    auto format(mce::UUID const& t, FormatContext& ctx) const {
        return formatter<std::string>::format(t.asString(), ctx);
    }
};

namespace unite_ban {

struct OnClientAuthenticatedHook;

struct UniteBan::Impl {
public:
    ll::memory::HookRegistrar<OnClientAuthenticatedHook> mHooks;
    std::shared_ptr<ll::coro::InterruptableSleep>        mSleep{std::make_shared<ll::coro::InterruptableSleep>()};
    std::shared_ptr<bool>                                mRunning{std::make_shared<bool>(true)};
    ll::thread::ThreadPoolExecutor                       mThreadPool{ll::mod::NativeMod::current()->getName()};

public:
    Impl() {
        ll::coro::keepThis([&]() -> ll::coro::CoroTask<> {
            auto sleep = mSleep;
            auto running = mRunning;
            while (*running) {
                co_await sleep->sleepFor(std::chrono::seconds(10));
                if (!*running) break;
                
            }
            co_return;
        }).launch(mThreadPool);
    }
    ~Impl() {
        *mRunning = false;
        mSleep->interrupt();
        mThreadPool.destroy(); // join all threads
    }
};

UniteBan& UniteBan::getInstance() {
    static UniteBan instance;
    return instance;
}
UniteBan::UniteBan() : mImpl(nullptr) {}
UniteBan::~UniteBan() { disable(); }
UniteBan::Impl& UniteBan::getImpl() { return *mImpl; }

void UniteBan::enable() {
    if (!mImpl) mImpl = std::make_unique<Impl>();
}
void UniteBan::disable() {
    if (mImpl) mImpl.reset();
}

LL_TYPE_INSTANCE_HOOK(
    OnClientAuthenticatedHook,
    HookPriority::Normal,
    ServerNetworkHandler,
    &ServerNetworkHandler::_onClientAuthenticated,
    void,
    NetworkIdentifier const& source,
    ConnectionRequest const& request
) {
    UniteBan::getInstance().getImpl().mThreadPool.execute([&]() -> void {
        using namespace ll::i18n_literals;
        auto& logger         = ll::mod::NativeMod::current()->getLogger();
        auto& cert           = request.mGameServerToken;
        auto  playerName     = cert->getIdentityName();
        auto  playerXuid     = cert->getXuid(false);
        auto  playerUuid     = cert->getIdentity();
        auto  playerClientId = request.getDeviceId();
        auto  playerLanguage = std::as_const(request.mRawToken->mDataInfo)["LanguageCode"].asString(
            std::string{ll::i18n::getDefaultLocaleCode()}
        );

        // clang-format off
        auto  playerIp       = ll::service::getRakPeer()
            .and_then([&](auto& peer) -> std::optional<std::string> {
                if (auto address = peer.GetSystemAddressFromGuid(source.mGuid); address !=
                RakNet::UNASSIGNED_SYSTEM_ADDRESS()) {
                    auto result =
                        std::ranges::views::split(address.ToString('|'), '|')
                        | std::views::transform([](auto&& part) { return std::string_view{part.begin(),
                        part.end()}; }) | std::views::take(1) | std::ranges::to<std::vector>();
                    return result.empty() ? std::nullopt : std::optional{std::string{result[0]}};
                }
                return std::nullopt;
            })
            .value_or("127.0.0.1");
        // clang-format on

        auto result = [&]() -> std::optional<ll::Expected<>> {
            try {
                // clang-format off
                auto response = cpr::Post(
                    cpr::Url{
                        "http://uniteban.xyz:19132/api.php"
                    },
                    cpr::Body{nlohmann::json{
                        {"xuid", playerXuid},
                        {"uuid", playerUuid.asString()},
                        {"clientid", playerClientId},
                    }.dump()},
                    cpr::Header{{"Accept", "application/json"}, {"Content-Type", "application/json"}}
                );
                // clang-format on
                if (response.status_code != 200) {
                    return ll::makeStringError(
                        "Request failed. status code: {0}, response: {1}"_tr(response.status_code, response.text)
                    );
                }
                auto data = nlohmann::json::parse(response.text);
                if (!data.contains("exists") || !data["exists"].is_boolean()) {
                    return ll::makeStringError("Invalid response. missing exists field"_tr());
                }
                if (data["exists"].get<bool>()) {
                    auto reason = data.contains("reason") && data["reason"].is_string()
                                    ? data["reason"].get<std::string>()
                                    : "Unknown Reason"_trl(playerLanguage);
                    disconnectClient(
                        source,
                        Connection::DisconnectFailReason::Kicked,
                        "You have been banned.\n{0}\nComplaint link\nhttp://uniteban.xyz:19132/appeal.php"_trl(
                            playerLanguage,
                            reason
                        ),
                        std::nullopt,
                        false
                    );
                } else {
                    ll::thread::ServerThreadExecutor::getDefault().execute([&]() -> void { origin(source, request); });
                }
            } catch (...) {
                return ll::makeExceptionError();
            }
            return std::nullopt;
        }();
        if (result) {
            try {
                logger.error(
                    "Failed to check player ban. name: {0}, xuid: {1}, uuid: {2}, client_id: {3}",
                    playerName,
                    playerXuid,
                    playerUuid,
                    playerClientId
                );
                result->error().log(logger);
                disconnectClient(
                    source,
                    Connection::DisconnectFailReason::Kicked,
                    "UniteBan check failed. Please try again later."_trl(playerLanguage),
                    std::nullopt,
                    false
                );
            } catch (...) {}
        }
    });
}

} // namespace unite_ban

NetherNet::P2P::NetworkID::NetworkID(NetherNet::P2P::NetworkID const&)       = default;
NetherNet::Realms::NetworkID::NetworkID(NetherNet::Realms::NetworkID const&) = default;