#pragma once

#include <string>

namespace floppa::gui {

bool split_pool_endpoint(const std::string& url_or_endpoint, std::string& host, int& port);
double measure_tcp_latency_ms(const std::string& host, int port, int timeout_ms);

}
