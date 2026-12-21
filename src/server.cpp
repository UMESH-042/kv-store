#include <httplib.h>
#include "http_json.h"
#include "kv_store.h"
#include <cstdlib>
#include <iostream>
#include <regex>
#include <stdexcept>

using namespace httplib;

namespace {
void reply(Response& out, http_json::Result result) {
    out.status = result.status;
    if (!result.body.empty()) out.set_content(result.body, "application/json");
}
void error(Response& out, int status, const std::string& reason) {
    reply(out, http_json::error(status, reason));
}
void routes(Server& server, KVStore& db, const std::string& token) {
    server.set_default_headers({{"Cache-Control","no-store"}});
    server.set_pre_routing_handler([auth="Bearer "+token](const Request& req, Response& out) {
        if (req.path != "/health" && (req.get_header_value_count("Authorization") != 1 ||
            req.get_header_value("Authorization") != auth)) {
            out.set_header("WWW-Authenticate","Bearer");
            error(out,401,"authentication required");
            return Server::HandlerResponse::Handled;
        }
        return Server::HandlerResponse::Unhandled;
    });
    server.set_exception_handler([](const Request&, Response& out, std::exception_ptr) {
        error(out,500,"database operation failed");
    });
    server.Get("/health", [](const Request&, Response& out) {
        reply(out, {200, R"({"status":"ok"})"});
    });
    const std::string route = R"(/v1/kv/([A-Za-z0-9_:-][A-Za-z0-9_:.-]{0,127}))";
    server.Put(route,[&db](const Request& req, Response& out) {
        static const std::regex jsonType(R"(application/json(\s*;\s*charset=utf-8)?)",std::regex::icase);
        if (!std::regex_match(req.get_header_value("Content-Type"),jsonType))
            return error(out,415,"use application/json");
        reply(out, http_json::put(db, req.matches[1].str(), req.body));
    });
    server.Get(route,[&db](const Request& req, Response& out) {
        reply(out, http_json::get(db, req.matches[1].str()));
    });
    server.Delete(route,[&db](const Request& req, Response& out) {
        db.erase(req.matches[1].str());
        out.status=204;
    });
    server.Get("/v1/scan",[&db](const Request& req, Response& out) {
        auto prefix=req.get_param_value("prefix");
        static const std::regex valid(R"([A-Za-z0-9_:-][A-Za-z0-9_:.-]{0,127})");
        if (req.params.size()!=1 || !std::regex_match(prefix,valid))
            return error(out,400,"supply one nonempty prefix");
        reply(out, http_json::scan(db, prefix));
    });
    server.Get("/v1/stats",[&db](const Request&, Response& out) {
        reply(out, http_json::stats(db));
    });
    server.Post("/v1/admin/flush",[&db](const Request&,Response& out){ db.flush(); out.status=204; });
    server.Post("/v1/admin/compact",[&db](const Request&,Response& out){ db.compact(); out.status=204; });
}
} // namespace

int main(int argc,char** argv) try {
    if (argc!=3 || !*argv[1] || !std::regex_match(argv[2],std::regex("[0-9]{1,5}")))
        throw std::invalid_argument("usage: kv-server DATA_ROOT PORT");
    int port=std::stoi(argv[2]);
    if (port>65535) throw std::invalid_argument("invalid port");
    auto token=std::getenv("KV_TOKEN");
    if (!token || !std::regex_match(token,std::regex("[a-fA-F0-9]{64}")))
        throw std::invalid_argument("Set KV_TOKEN to 64 random hex characters.");
    KVStore db(std::string(argv[1])+"/http-json-v1");
    Server server;
    server.new_task_queue=[] { return new ThreadPool(4,4,32); };
    server.set_payload_max_length(65536);
    server.set_read_timeout(5);
    server.set_write_timeout(5);
    server.set_keep_alive_max_count(32);
    routes(server,db,token);
    if (!port) port=server.bind_to_any_port("127.0.0.1");
    else if (!server.bind_to_port("127.0.0.1",port)) port=-1;
    if (port<=0) throw std::runtime_error("Cannot bind loopback port");
    std::cout<<"http://127.0.0.1:"<<port<<std::endl;
    return server.listen_after_bind()?0:1;
} catch (const std::exception& e) {
    std::cerr<<e.what()<<'\n';
    return 1;
}
