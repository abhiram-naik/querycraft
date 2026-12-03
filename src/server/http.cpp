#include "http.h"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

#include <atomic>
#include <cctype>
#include <csignal>
#include <cstring>
#include <iostream>
#include <stdexcept>
#include <thread>

namespace qc::http {

std::string statusText(int status) {
  switch (status) {
    case 200: return "OK";
    case 204: return "No Content";
    case 400: return "Bad Request";
    case 404: return "Not Found";
    case 405: return "Method Not Allowed";
    case 408: return "Request Timeout";
    case 413: return "Payload Too Large";
    case 429: return "Too Many Requests";
    case 431: return "Request Header Fields Too Large";
    case 500: return "Internal Server Error";
    case 503: return "Service Unavailable";
    default: return "Unknown";
  }
}

namespace {

std::atomic<int> active{0};

bool sendAll(int fd, const std::string& data) {
  size_t sent = 0;
  while (sent < data.size()) {
    ssize_t n = ::send(fd, data.data() + sent, data.size() - sent, MSG_NOSIGNAL);
    if (n <= 0) return false;
    sent += static_cast<size_t>(n);
  }
  return true;
}

void writeResponse(int fd, const Response& r) {
  std::string out = "HTTP/1.1 " + std::to_string(r.status) + " " + statusText(r.status) + "\r\n";
  out += "Content-Type: " + r.contentType + "\r\n";
  out += "Content-Length: " + std::to_string(r.body.size()) + "\r\n";
  out += "Connection: close\r\n";
  out += "X-Content-Type-Options: nosniff\r\n";
  for (const auto& [k, v] : r.headers) out += k + ": " + v + "\r\n";
  out += "\r\n";
  out += r.body;
  sendAll(fd, out);
}

Response error(int status, const std::string& msg) {
  Response r;
  r.status = status;
  r.body = msg + "\n";
  return r;
}

std::string lowerStr(std::string s) {
  for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  return s;
}

std::string trim(const std::string& s) {
  size_t b = s.find_first_not_of(" \t");
  if (b == std::string::npos) return "";
  size_t e = s.find_last_not_of(" \t\r");
  return s.substr(b, e - b + 1);
}

// Reads and parses one request. Returns false (after writing an error
// response where useful) if the request is malformed or too large.
bool readRequest(int fd, const ServerOptions& opt, Request& req) {
  std::string buf;
  char chunk[4096];
  size_t headerEnd;
  while ((headerEnd = buf.find("\r\n\r\n")) == std::string::npos) {
    if (buf.size() > opt.maxHeaderBytes) {
      writeResponse(fd, error(431, "headers too large"));
      return false;
    }
    ssize_t n = ::recv(fd, chunk, sizeof chunk, 0);
    if (n <= 0) return false;
    buf.append(chunk, static_cast<size_t>(n));
  }

  std::string head = buf.substr(0, headerEnd);
  size_t lineEnd = head.find("\r\n");
  std::string requestLine = head.substr(0, lineEnd);
  size_t sp1 = requestLine.find(' ');
  size_t sp2 = requestLine.find(' ', sp1 + 1);
  if (sp1 == std::string::npos || sp2 == std::string::npos) {
    writeResponse(fd, error(400, "bad request line"));
    return false;
  }
  req.method = requestLine.substr(0, sp1);
  std::string target = requestLine.substr(sp1 + 1, sp2 - sp1 - 1);
  size_t q = target.find('?');
  req.path = target.substr(0, q);
  if (q != std::string::npos) req.query = target.substr(q + 1);

  size_t pos = lineEnd == std::string::npos ? head.size() : lineEnd + 2;
  while (pos < head.size()) {
    size_t e = head.find("\r\n", pos);
    if (e == std::string::npos) e = head.size();
    std::string line = head.substr(pos, e - pos);
    size_t colon = line.find(':');
    if (colon != std::string::npos) req.headers[lowerStr(trim(line.substr(0, colon)))] = trim(line.substr(colon + 1));
    pos = e + 2;
  }

  size_t contentLength = 0;
  std::string cl = req.header("content-length");
  if (!cl.empty()) {
    try {
      contentLength = std::stoul(cl);
    } catch (...) {
      writeResponse(fd, error(400, "bad Content-Length"));
      return false;
    }
  }
  if (contentLength > opt.maxBodyBytes) {
    writeResponse(fd, error(413, "request body too large (max " + std::to_string(opt.maxBodyBytes) + " bytes)"));
    return false;
  }
  req.body = buf.substr(headerEnd + 4);
  while (req.body.size() < contentLength) {
    ssize_t n = ::recv(fd, chunk, sizeof chunk, 0);
    if (n <= 0) return false;
    req.body.append(chunk, static_cast<size_t>(n));
  }
  req.body.resize(contentLength);
  return true;
}

void handleConnection(int fd, const ServerOptions& opt, const Handler& handler) {
  Request req;
  if (readRequest(fd, opt, req)) {
    Response res;
    try {
      res = handler(req);
    } catch (const std::exception& e) {
      std::cerr << "handler error: " << e.what() << "\n";
      res = error(500, "internal server error");
    }
    writeResponse(fd, res);
  }
  ::close(fd);
}

}  // namespace

void serve(const ServerOptions& opt, const Handler& handler) {
  std::signal(SIGPIPE, SIG_IGN);
  int listener = ::socket(AF_INET, SOCK_STREAM, 0);
  if (listener < 0) throw std::runtime_error("socket() failed");
  int yes = 1;
  ::setsockopt(listener, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof yes);
  sockaddr_in addr{};
  addr.sin_family = AF_INET;
  addr.sin_addr.s_addr = htonl(INADDR_ANY);
  addr.sin_port = htons(static_cast<uint16_t>(opt.port));
  if (::bind(listener, reinterpret_cast<sockaddr*>(&addr), sizeof addr) != 0)
    throw std::runtime_error("cannot bind port " + std::to_string(opt.port) + ": " + std::strerror(errno));
  if (::listen(listener, 128) != 0) throw std::runtime_error("listen() failed");
  std::cout << "QueryCraft playground listening on http://0.0.0.0:" << opt.port << std::endl;

  while (true) {
    int fd = ::accept(listener, nullptr, nullptr);
    if (fd < 0) continue;
    timeval tv{opt.socketTimeoutSeconds, 0};
    ::setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
    ::setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv);
    if (active.load() >= opt.maxConcurrent) {
      writeResponse(fd, error(503, "server busy, try again"));
      ::close(fd);
      continue;
    }
    ++active;
    std::thread([fd, &opt, &handler] {
      handleConnection(fd, opt, handler);
      --active;
    }).detach();
  }
}

}  // namespace qc::http
