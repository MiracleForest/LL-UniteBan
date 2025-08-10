#include "unite_ban/UniteBan.h"
#include "unite_ban/Event.h"
#include <Poco/Net/NetworkInterface.h>
#include <cpr/cpr.h>
#include <ll/api/Config.h>
#include <ll/api/command/CommandHandle.h>
#include <ll/api/command/CommandRegistrar.h>
#include <ll/api/command/runtime/RuntimeOverload.h>
#include <ll/api/coro/CoroTask.h>
#include <ll/api/coro/InterruptableSleep.h>
#include <ll/api/event/EventBus.h>
#include <ll/api/i18n/I18n.h>
#include <ll/api/io/FileUtils.h>
#include <ll/api/memory/Hook.h>
#include <ll/api/mod/NativeMod.h>
#include <ll/api/service/Bedrock.h>
#include <ll/api/service/PlayerInfo.h>
#include <ll/api/thread/ServerThreadExecutor.h>
#include <ll/api/thread/ThreadPoolExecutor.h>
#include <ll/api/utils/ErrorUtils.h>
#include <ll/api/utils/RandomUtils.h>
#include <mc/certificates/WebToken.h>
#include <mc/deps/raknet/RakNet.h>
#include <mc/deps/raknet/RakPeer.h>
#include <mc/network/ConnectionRequest.h>
#include <mc/network/ServerNetworkHandler.h>
#include <mc/server/PropertiesSettings.h>
#include <mc/server/commands/CommandOrigin.h>
#include <mc/server/commands/CommandOutput.h>
#include <mc/server/commands/MinecraftCommands.h>
#include <mc/world/Minecraft.h>
#include <mc/world/level/GameplayUserManager.h>
#include <mc/world/level/Level.h>

namespace unite_ban {

using namespace ll::i18n_literals;
using namespace unite_ban::event;
struct OnClientAuthenticatedHook;

struct UniteBan::Impl {
public:
    struct Config {
        int                        version           = 2;
        double                     timeout           = 3;                           // 超时时间
        bool                       autoUploadBanInfo = true;                        // 自动上传被封禁玩家的信息
        std::optional<std::string> token             = std::nullopt;                // 服务器令牌
        struct {                                                                    // API
            std::string checkUrl        = "https://uniteban.mcwaf.cn/api.php";      // 检查封禁的URL
            std::string banUrl          = "https://uniteban.mcwaf.cn/innerapi.php"; // 封禁的URL
            std::string uploadServerUrl = "https://uniteban.mcwaf.cn/servers.php?action=update"; // 上传服务器信息的URL
        } url;
        struct {                // 定时检查封禁
            bool enable = true; // 是否启用
            struct {            // 检查时间间隔
                ulong min = 10; // 最小时间间隔
                ulong max = 60; // 最大时间间隔
            } time;
        } intervalCheck;
        struct {                // 定时上传服务器信息
            bool enable = true; // 是否启用
            struct {
                ulong min = 10; // 最小时间间隔
                ulong max = 60; // 最大时间间隔
            } time;
        } uploadServerInfo;
        struct {                                                                         // 命令配置
            bool                   enable               = true;                          // 是否启用
            bool                   playerNameCompletion = true;                          // 是否启用玩家名补全
            std::string            command              = "uniteban";                    // 命令名称
            std::string            alias                = "cloudban";                    // 命令别名
            CommandPermissionLevel permission           = CommandPermissionLevel::Owner; // 命令权限
        } command;
    };
    struct RequestData {
        std::string name;
        std::string xuid;
        mce::UUID   uuid;
        std::string clientid;
        std::string pfid;
        std::string ip;
        std::string language;
    };

public:
    Config                                               mConfig;
    ll::DenseSet<std::string>                            mPlayerNames;
    ll::memory::HookRegistrar<OnClientAuthenticatedHook> mHooks;
    std::shared_ptr<ll::coro::InterruptableSleep>        mSleep{std::make_shared<ll::coro::InterruptableSleep>()};
    std::shared_ptr<bool>                                mRunning{std::make_shared<bool>(true)};
    ll::thread::ThreadPoolExecutor                       mThreadPool{ll::mod::NativeMod::current()->getName()};

public:
    Impl() {
        auto self       = ll::mod::NativeMod::current();
        auto configPath = self->getConfigDir() / "config.json";
        try {
            ll::config::loadConfig(mConfig, configPath);
            if (mConfig.intervalCheck.time.min >= mConfig.intervalCheck.time.max) {
                mConfig.intervalCheck.time.max = mConfig.intervalCheck.time.min + 1;
            }
            if (mConfig.uploadServerInfo.time.min >= mConfig.uploadServerInfo.time.max) {
                mConfig.uploadServerInfo.time.max = mConfig.uploadServerInfo.time.min + 1;
            }
        } catch (...) {
            self->getLogger().error("Failed to load config file"_tr());
            ll::error_utils::printCurrentException(self->getLogger());
            std::filesystem::copy_file(
                configPath,
                self->getConfigDir() / fmt::format("config-{0:%Y-%m%d %H-%M-%S}.json", fmt::gmtime(std::time(nullptr))),
                std::filesystem::copy_options::overwrite_existing
            );
        }
        ll::config::saveConfig(mConfig, configPath);

        if (mConfig.intervalCheck.enable) {
            ll::coro::keepThis([&]() -> ll::coro::CoroTask<> {
                auto sleep   = mSleep;
                auto running = mRunning;
                while (*running) {
                    co_await sleep->sleepFor(std::chrono::seconds(
                        ll::random_utils::rand(mConfig.intervalCheck.time.min, mConfig.intervalCheck.time.max)
                    ));
                    if (!*running) break;
                    try {
                        auto serverNetworkHandler = ll::service::getServerNetworkHandler();
                        for (auto& [source, connection] : *serverNetworkHandler->mClients) {
                            if (!*running) break;
                            auto requestData = getRequestData(source, *connection->mPrimaryRequest);
                            if (publish(TryCheckBanEvent(
                                    source,
                                    *connection->mPrimaryRequest,
                                    reinterpret_cast<event::RequestData&>(requestData)
                                ))) {
                                continue;
                            }
                            if (auto result = checkBan(requestData); result.has_value() && result->has_value()) {
                                if (!*running) break;
                                if (publish(CheckBanFailEvent(
                                        source,
                                        *connection->mPrimaryRequest,
                                        reinterpret_cast<event::RequestData&>(requestData),
                                        **result
                                    ))) {
                                    continue;
                                }
                                serverNetworkHandler->disconnectClient(
                                    source,
                                    Connection::DisconnectFailReason::Kicked,
                                    "You have been banned.\n{0}\nComplaint link\nhttps://uniteban.mcwaf.cn/appeal.php"_trl(
                                        requestData.language,
                                        **result
                                    ),
                                    std::nullopt,
                                    false
                                );
                            }
                        }
                    } catch (...) {}
                }
                co_return;
            }).launch(mThreadPool);
        }

        if (mConfig.uploadServerInfo.enable) {
            ll::coro::keepThis([&]() -> ll::coro::CoroTask<> {
                auto sleep   = mSleep;
                auto running = mRunning;
                while (*running) {
                    co_await sleep->sleepFor(std::chrono::seconds(
                        ll::random_utils::rand(mConfig.uploadServerInfo.time.min, mConfig.uploadServerInfo.time.max)
                    ));
                    if (!*running) break;
                    // clang-format off
                    static auto& users = *ll::service::getServerNetworkHandler()->mClients;
                    static auto ports = ll::service::getPropertiesSettings()
                        .transform([](PropertiesSettings& settings) {
                            return std::pair{settings.mServerPort, settings.mServerPortv6};
                        })
                        .value_or({19132, 19133});
                    static auto& maxNumPlayers = ll::service::getServerNetworkHandler()->mMaxNumPlayers;

                    try {
                        auto data = nlohmann::json{
                            {"mac", getMacs()},
                            {"token", getToken()},
                            {"portV4", ports.first},
                            {"portV6", ports.second},
                            {"online", users.size()},
                            {"max", maxNumPlayers},
                            {
                                "players", 
                                [&]() -> nlohmann::json {
                                    auto result = nlohmann::json::array();
                                    for (auto& [source, connection] : users) {
                                        result.push_back(
                                            ll::reflection::serialize<nlohmann::json>(
                                                getRequestData(
                                                    source,
                                                    *connection->mPrimaryRequest
                                                )
                                            ).value()
                                        );
                                    }
                                    return result;
                                }()
                            }
                        }.dump();
                        self->getLogger().debug("Uploading server info, data: {0}", data);
                        cpr::Post(
                            cpr::Url{mConfig.url.uploadServerUrl},
                            cpr::Timeout{static_cast<int>(mConfig.timeout * 1000.0)},
                            cpr::Body{data},
                            cpr::Header{
                                {"Accept", "application/json"},
                                {"Content-Type", "application/json"}
                            }
                        );
                    } catch (...) {}
                    // clang-format on
                }
                co_return;
            }).launch(mThreadPool);
        }

        if (mConfig.command.enable) {
            ll::thread::ServerThreadExecutor::getDefault().execute([&]() -> void {
                auto& commandRegistrar = ll::command::CommandRegistrar::getInstance();
                if (mConfig.command.playerNameCompletion) {
                    for (auto& info : ll::service::PlayerInfo::getInstance().entries()) {
                        mPlayerNames.insert(info.name);
                    }
                    if (commandRegistrar.hasEnum("OfflinePlayer")) {
                        commandRegistrar.setSoftEnumValues("OfflinePlayer", {mPlayerNames.begin(), mPlayerNames.end()});
                    } else {
                        commandRegistrar.tryRegisterSoftEnum(
                            "OfflinePlayer",
                            {mPlayerNames.begin(), mPlayerNames.end()}
                        );
                    }
                }

                auto& cmd = ll::command::CommandRegistrar::getInstance().getOrCreateCommand(
                    mConfig.command.command,
                    "Cloud ban"_tr(),
                    mConfig.command.permission
                );
                if (!mConfig.command.alias.empty()) cmd.alias(mConfig.command.alias);
                auto overload = cmd.runtimeOverload();
                if (mConfig.command.playerNameCompletion) {
                    (void)overload.required("name", ll::command::ParamKind::SoftEnum, "OfflinePlayer");
                } else {
                    (void)overload.required("name", ll::command::ParamKind::String);
                }
                overload.required("reason", ll::command::ParamKind::String)
                    .execute(
                        [this](
                            CommandOrigin const&               origin,
                            CommandOutput&                     output,
                            ll::command::RuntimeCommand const& self
                        ) -> void {
                            auto name   = self["name"].get<ll::command::ParamKind::SoftEnum>();
                            auto reason = self["reason"].get<ll::command::ParamKind::String>();

                            auto requestData = [&]() -> std::optional<RequestData> {
                                if (auto* player = origin.getLevel()->getPlayer(name);
                                    player && !player->isSimulated()) {
                                    player->disconnect(
                                        "You have been banned.\n{0}\nComplaint link\nhttps://uniteban.mcwaf.cn/appeal.php"_trl(
                                            player->getLocaleCode(),
                                            reason
                                        )
                                    );
                                    return getRequestData(
                                        player->getNetworkIdentifier(),
                                        *player->getConnectionRequest()
                                    );
                                } else if (auto info = ll::service::PlayerInfo::getInstance().fromName(name)) {
                                    return RequestData{name, info->xuid, info->uuid, "", "", "", ""};
                                } else {
                                    return std::nullopt;
                                }
                            }();

                            if (!requestData)
                                return output.error("Failed to get player info"_trl(getLanguageCode(origin)));

                            mThreadPool.execute(
                                [requestData,
                                 reason,
                                 origin = std::shared_ptr{origin.clone()},
                                 output = std::make_shared<CommandOutput>(output),
                                 this]() -> void {
                                    if (auto result = uploadBan(*requestData, reason, getLanguageCode(*origin));
                                        result) {
                                        output->success("Successfully uploaded ban"_trl(getLanguageCode(*origin)));
                                    } else {
                                        output->error("Failed to upload ban"_trl(getLanguageCode(*origin)));
                                        result.error().log(*output);
                                    }
                                    ll::thread::ServerThreadExecutor::getDefault().execute([origin, output]() -> void {
                                        ll::service::getMinecraft()->mCommands->handleOutput(*origin, *output);
                                    });
                                }
                            );
                        }
                    );
            });
        }
    }
    ~Impl() {
        *mRunning = false;
        mSleep->interrupt();
        mThreadPool.destroy(); // join all threads
    }
    ll::DenseSet<std::string> const& getMacs() {
        static auto result = []() -> ll::DenseSet<std::string> {
            // clang-format off
            return Poco::Net::NetworkInterface::list()
                | std::views::filter([](auto& mac) { return !mac.macAddress().empty(); })
                | std::views::transform([](auto& iface) {
                    return fmt::format("{0:X}", fmt::join(iface.macAddress(), "-"));
                })
                | std::ranges::to<ll::DenseSet<std::string>>();
            // clang-format on
        }();
        return result;
    }
    std::string const& getToken() {
        static std::string serverUuid = mConfig.token.value_or(ll::string_utils::replaceAll(
            *ll::file_utils::readFile(ll::mod::getModsRoot() / u8"LeviLamina" / u8"data" / u8"statisticsUuid"),
            "-",
            ""
        ));
        return serverUuid;
    }
    std::string getClientIp(NetworkIdentifier const& networkIdentifier) {
        // clang-format off
        return ll::service::getRakPeer()
            .and_then([&](RakNet::RakPeer& peer) -> std::optional<std::string> {
                if (
                    auto address = peer.GetSystemAddressFromGuid(networkIdentifier.mGuid);
                    address != RakNet::UNASSIGNED_SYSTEM_ADDRESS()
                ) {
                    auto ipAndPort = address.ToString('|');
                    return ipAndPort.find('|') != std::string::npos
                        ? std::optional{ipAndPort.substr(0, ipAndPort.find('|'))}
                        : std::nullopt;
                }
                return std::nullopt;
            })
            .value_or("127.0.0.1");
        // clang-format on
    }
    RequestData getRequestData(NetworkIdentifier const& source, ConnectionRequest const& request) {
        return RequestData{
            request.mLegacyMultiplayerToken->getIdentityName(),
            request.mLegacyMultiplayerToken->getXuid(false),
            request.mLegacyMultiplayerToken->getIdentity(),
            request.getDeviceId(),
            request.getPlayFabIdUnverified(),
            getClientIp(source),
            std::as_const(request.mRawToken->mDataInfo)["LanguageCode"].asString(
                std::string{ll::i18n::getDefaultLocaleCode()}
            )
        };
    }
    std::string getLanguageCode(CommandOrigin const& origin) {
        if (auto* entity = origin.getEntity(); entity && entity->isPlayer()) {
            return static_cast<Player*>(entity)->getLocaleCode();
        }
        return std::string{ll::i18n::getDefaultLocaleCode()};
    }
    ll::Expected<std::optional<std::string>> checkBan(RequestData const& requestData) try {
        using namespace ll::i18n_literals;

        auto& logger = ll::mod::NativeMod::current()->getLogger();
        if (logger.shouldLog(ll::io::LogLevel::Debug)) {
            logger.debug("Request: {0}", ll::reflection::serialize<nlohmann::json>(requestData)->dump());
        }

        // clang-format off
        auto response = cpr::Post(
            cpr::Url{mConfig.url.checkUrl},
            cpr::Timeout{static_cast<int>(mConfig.timeout * 1000.0)},
            cpr::Body{ll::reflection::serialize<nlohmann::json>(requestData)->dump()},
            cpr::Header{
                {"Accept", "application/json"},
                {"Content-Type", "application/json"}
            }
        );
        // clang-format on

        if (logger.shouldLog(ll::io::LogLevel::Debug)) {
            logger.debug("Response: {0}", response.text);
        }

        if (response.status_code != 200 && response.text.empty()) {
            return ll::makeStringError("Request failed. status code: {0}"_tr(response.status_code));
        }

        auto data = nlohmann::json::parse(response.text);
        if (!data.contains("exists") || !data["exists"].is_boolean()) {
            return ll::makeStringError("Invalid response. missing {0} field"_tr("exists"));
        }

        if (data["exists"].get<bool>()) {
            if (mConfig.autoUploadBanInfo) {
                mThreadPool.execute([requestData, this]() -> void { uploadBan(requestData); });
            }

            // clang-format off
            return data.contains("reason") && data["reason"].is_string()
                ? data["reason"].get<std::string>()
                : "Unknown Reason"_trl(requestData.language);
            // clang-format on
        }

        return std::nullopt;
    } catch (...) {
        return ll::makeExceptionError();
    }
    ll::Expected<>
    uploadBan(RequestData const& requestData, std::string const& reason = "", std::string const& language = "") try {
        using namespace ll::i18n_literals;

        auto& logger = ll::mod::NativeMod::current()->getLogger();
        if (logger.shouldLog(ll::io::LogLevel::Debug)) {
            // clang-format of
            logger.debug(
                "Request: {0}",
                ll::reflection::serialize<nlohmann::json>(requestData)
                    .transform([&](nlohmann::json const& json) -> nlohmann::json {
                        auto result = nlohmann::json{
                            {"mac",    getMacs() },
                            {"token",  getToken()},
                            {"reason", reason    }
                        };
                        result.merge_patch(json);
                        return result;
                    })
                    ->dump()
            );
            // clang-format on
        }

        // clang-format off
        auto response = cpr::Post(
            cpr::Url{mConfig.url.banUrl},
            cpr::Timeout{static_cast<int>(mConfig.timeout * 1000.0)},
            cpr::Body{
                ll::reflection::serialize<nlohmann::json>(requestData)
                    .transform([&](nlohmann::json const& json) -> nlohmann::json {
                        auto result = nlohmann::json{
                            {"mac",    getMacs() },
                            {"token",  getToken()},
                            {"reason", reason    }
                        };
                        result.merge_patch(json);
                        return result;
                    })->dump()
            },
            cpr::Header{
                {"Accept", "application/json"},
                {"Content-Type", "application/json"}
            }
        );
        // clang-format on

        if (logger.shouldLog(ll::io::LogLevel::Debug)) {
            logger.debug("Response: {0}", response.text);
        }

        if (response.status_code != 200 && response.text.empty()) {
            return ll::makeStringError("Request failed. status code: {0}"_tr(response.status_code));
        }

        auto data = nlohmann::json::parse(response.text);
        if (!data.contains("status") || !data["status"].is_string()) {
            return ll::makeStringError("Invalid response. missing {0} field"_trl(language, "status"));
        }

        if (data["status"].get<std::string>() != "success") {
            return ll::makeStringError("Upload failed. response: {0}"_trl(
                language,
                ll::i18n::getInstance().get(data["message"].get<std::string>(), language)
            ));
        }

        return {};
    } catch (...) {
        return ll::makeExceptionError();
    }
    template <std::derived_from<ll::event::Event> T>
        requires(ll::traits::is_derived_from_specialization_of_v<T, ll::event::Cancellable>)
    bool publish(T&& event) {
        ll::event::EventBus::getInstance().publish(event);
        return event.isCancelled();
    }
    template <std::derived_from<ll::event::Event> T>
        requires(!ll::traits::is_derived_from_specialization_of_v<T, ll::event::Cancellable>)
    void publish(T&& event) {
        ll::event::EventBus::getInstance().publish(event);
    }
    template <std::derived_from<ll::event::Event> T>
    auto publish(T& event) {
        return publish<T>(std::forward<T>(event));
    }
    template <std::derived_from<ll::event::Event> T, typename... Args>
    auto publish(Args&&... args) {
        return publish(T{std::forward<Args>(args)...});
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
    auto& impl = UniteBan::getInstance().getImpl();
    impl.mThreadPool.execute([&]() -> void {
        using namespace ll::i18n_literals;

        try {
            auto requestData = impl.getRequestData(source, request);

            if (impl.publish<TryCheckBanEvent>(source, request, reinterpret_cast<RequestData&>(requestData))) {
                return ll::thread::ServerThreadExecutor::getDefault().execute([&]() -> void {
                    origin(source, request);
                });
            }
            auto result = impl.checkBan(requestData);

            if (!result.has_value()) { // 出现错误
                try {
                    auto checkErrorEvent = CheckBanErrorEvent(
                        source,
                        request,
                        reinterpret_cast<RequestData&>(requestData),
                        reinterpret_cast<ll::Expected<> const&>(result)
                    );
                    if (impl.publish(checkErrorEvent)) {
                        return ll::thread::ServerThreadExecutor::getDefault().execute([&]() -> void {
                            origin(source, request);
                        });
                    }
                    auto& logger = ll::mod::NativeMod::current()->getLogger();
                    logger.error(
                        "Failed to check player ban. data: {0}",
                        ll::reflection::serialize<nlohmann::json>(requestData)->dump()
                    );
                    result.error().log(logger);
                    disconnectClient(
                        source,
                        Connection::DisconnectFailReason::Kicked,
                        "UniteBan check failed. Please try again later."_trl(requestData.language),
                        std::nullopt,
                        false
                    );
                } catch (...) {}
            } else if (result->has_value()) { // 被封禁
                if (impl.publish<CheckBanFailEvent>(
                        source,
                        request,
                        reinterpret_cast<RequestData&>(requestData),
                        **result
                    )) {
                    return ll::thread::ServerThreadExecutor::getDefault().execute([&]() -> void {
                        origin(source, request);
                    });
                }
                disconnectClient(
                    source,
                    Connection::DisconnectFailReason::Kicked,
                    "You have been banned.\n{0}\nComplaint link\nhttps://uniteban.mcwaf.cn/appeal.php"_trl(
                        requestData.language,
                        **result
                    ),
                    std::nullopt,
                    false
                );
            } else { // 没有被封禁
                ll::thread::ServerThreadExecutor::getDefault().execute([&, name = requestData.name]() -> void {
                    origin(source, request);
                    if (impl.mConfig.command.enable && impl.mConfig.command.playerNameCompletion && !name.empty()
                        && !impl.mPlayerNames.contains(name)) {
                        impl.mPlayerNames.insert(name);
                        ll::command::CommandRegistrar::getInstance().addSoftEnumValues("OfflinePlayer", {name});
                    }
                });
                impl.publish<CheckBanPassEvent>(source, request, reinterpret_cast<RequestData&>(requestData));
            }
        } catch (...) {}
    });
}

} // namespace unite_ban

NetherNet::P2P::NetworkID::NetworkID(NetherNet::P2P::NetworkID const&)       = default;
NetherNet::Realms::NetworkID::NetworkID(NetherNet::Realms::NetworkID const&) = default;