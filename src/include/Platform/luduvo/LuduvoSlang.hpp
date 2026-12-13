#pragma once

#include <future>

struct ClientPlatformConfiguration;
class Uri;
struct Client;

namespace luduvo
{
std::future<void> startSlangExport(const ClientPlatformConfiguration& config, const Uri& workspace, Client* client);
}
