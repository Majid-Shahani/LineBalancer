import srv.parser;
import srv.diagnostics;
import LineSimulator;
import httplib;
import std;

namespace {

constexpr const char* jsonType{"application/json"};

httplib::SSLServer g_Srv{"cert.pem", "key.pem"};
LS::Runner g_Runner{{}}; // the one runner of the server (Specs §9.1)

void setupServerSettings() {
  g_Srv.new_task_queue = [] {
    return new httplib::ThreadPool(2, 4); // 2 minimum, 4 maximum
  };
  g_Srv.set_keep_alive_max_count(0); // unlimited requests per tcp handshake
  g_Srv.set_keep_alive_timeout(5);   // in seconds
  g_Srv.set_payload_max_length(LS::maxBodyBytes); // 413 above 2 MiB
}

void setupExecutable() {
  auto stop{[](int) { g_Srv.stop(); }};
  std::signal(15, stop); // SIGTERM
  std::signal(2, stop);  // SIGINT
}

void reply(httplib::Response& res, int status, const std::string& body) {
  res.status = status;
  res.set_content(body, jsonType);
}

/// POST /simulation (Specs §3.2).
void submit(const httplib::Request& req, httplib::Response& res) {
  if (!req.get_header_value("Content-Type").starts_with("application/json"))
    return reply(res, 415, Srv::simpleErrorBody("unsupported_media_type"));

  auto model{Srv::parseRequest(req.body)};
  if (!model)
    return reply(res, Srv::httpStatus(model.error().kind), Srv::errorBody(model.error()));

  auto compiled{LS::compile(*model)};
  if (!compiled) {
    const Srv::ParseFailure failure{Srv::JSONError::Invalid, std::move(compiled.error())};
    return reply(res, Srv::httpStatus(failure.kind), Srv::errorBody(failure));
  }
  auto job{std::make_shared<const LS::Compilation>(std::move(*compiled))};
  if (auto started{g_Runner.start(job)}; !started) {
    if (started.error() == LS::StartError::Busy)
      return reply(res, 409, Srv::simpleErrorBody("busy"));
    return reply(res, 503, Srv::simpleErrorBody("resource_exhausted"));
  }
  reply(res, 202, Srv::acceptedBody(job->warnings));
}

/// GET /simulation/report (Specs §12.1).
void report(const httplib::Request& req, httplib::Response& res) {
  const auto detail{Srv::parseDetail(req.get_param_value("detail"))};
  if (!detail)
    return reply(res, 400, Srv::simpleErrorBody("bad_request", "detail must be summary or full"));
  const auto result{g_Runner.result()};
  if (!result) {
    switch (result.error()) {
    case LS::ResultError::NoJob:
      return reply(res, 404, Srv::simpleErrorBody("no_job"));
    case LS::ResultError::NotFinished:
      return reply(res, 409, Srv::notFinishedBody(g_Runner.status()));
    case LS::ResultError::Cancelled:
      return reply(res, 410, Srv::simpleErrorBody("cancelled"));
    case LS::ResultError::Failed:
      return reply(res, 500, Srv::simpleErrorBody("failed", g_Runner.status().message));
    }
  }
  reply(res, 200, Srv::reportToJson(**result, *detail));
}

/// DELETE /simulation (Specs §12.1).
void cancel(const httplib::Request&, httplib::Response& res) {
  if (auto c{g_Runner.cancel()}; !c)
    return c.error() == LS::CancelError::NoJob
               ? reply(res, 404, Srv::simpleErrorBody("no_job"))
               : reply(res, 409, Srv::simpleErrorBody("not_running"));
  reply(res, 200, Srv::statusToJson(g_Runner.status()));
}

} // namespace

int main() {
  setupExecutable();
  setupServerSettings();

  g_Srv.Post("/simulation", submit);
  g_Srv.Get("/simulation", [](const httplib::Request&, httplib::Response& res) {
    reply(res, 200, Srv::statusToJson(g_Runner.status()));
  });
  g_Srv.Get("/simulation/report", report);
  g_Srv.Delete("/simulation", cancel);

  std::cout << "\nServer Listening On localhost:8443\n";
  g_Srv.listen("localhost", 8443);
  std::cout << "\nServer Stopping.\n";

  return 0;
}
