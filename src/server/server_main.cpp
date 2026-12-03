// server_main.cpp - web SQL playground.
//
//   querycraft_server [--port N] [--web DIR]
//
// PORT in the environment overrides the default port (Render sets it).
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>

#include "http.h"
#include "playground.h"

int main(int argc, char** argv) {
  qc::http::ServerOptions serverOpts;
  std::string webDir = "web";
  if (const char* env = std::getenv("PORT")) serverOpts.port = std::atoi(env);
  for (int i = 1; i < argc; ++i) {
    std::string a = argv[i];
    if (a == "--port" && i + 1 < argc) serverOpts.port = std::atoi(argv[++i]);
    else if (a == "--web" && i + 1 < argc) webDir = argv[++i];
    else {
      std::cerr << "usage: querycraft_server [--port N] [--web DIR]\n";
      return 1;
    }
  }

  std::ifstream in(webDir + "/index.html");
  if (!in) {
    std::cerr << "cannot read " << webDir << "/index.html (use --web DIR)\n";
    return 1;
  }
  std::stringstream html;
  html << in.rdbuf();

  qc::PlaygroundOptions opts;
  opts.indexHtml = html.str();
  qc::Playground playground(opts);
  try {
    qc::http::serve(serverOpts, [&](const qc::http::Request& req) { return playground.handle(req); });
  } catch (const std::exception& e) {
    std::cerr << "fatal: " << e.what() << "\n";
    return 1;
  }
}
