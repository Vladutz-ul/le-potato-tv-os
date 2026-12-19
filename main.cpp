#include <iostream>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>
#include <map>
#include <algorithm>
#include <cctype>
#include <csignal>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <dirent.h>
#include <fcntl.h>
#include <unistd.h>
using namespace std;

const int PORT = 8080;
const size_t MAXREQ = 8192;
string IFACE; // wifi interface, detected once at startup

bool endsWith(const string& s, const string& e){ return s.size() >= e.size() && s.compare(s.size() - e.size(), e.size(), e) == 0; }

//determine MIME type based on file extension
string getMimeType(const string& f){
    if(endsWith(f, ".css")) return "text/css; charset=utf-8";
    if(endsWith(f, ".js")) return "application/javascript; charset=utf-8";
    if(endsWith(f, ".png")) return "image/png";
    if(endsWith(f, ".svg")) return "image/svg+xml";
    if(endsWith(f, ".json")) return "application/json";
    if(endsWith(f, ".ico")) return "image/x-icon";
    return "text/html; charset=utf-8"; //default
}

//read file content, "" on failure
string readFile(const string& filepath){
    ifstream file(filepath, ios::binary);
    if(!file.is_open()) return "";
    stringstream buffer;
    buffer << file.rdbuf();
    return buffer.str();
}

//send a full response, looping until every byte is written
void sendResp(int fd, int code, const string& type, const string& body){
    const char* text = code == 200 ? "OK" : code == 400 ? "Bad Request" : code == 403 ? "Forbidden" : code == 404 ? "Not Found" :
                       code == 405 ? "Method Not Allowed" : code == 413 ? "Payload Too Large" : code == 503 ? "Service Unavailable" : "Internal Server Error";
    string r = "HTTP/1.1 " + to_string(code) + " " + text + "\r\nContent-Type: " + type + "\r\nContent-Length: " + to_string(body.size()) +
               "\r\nCache-Control: no-cache\r\nConnection: close\r\n\r\n" + body;
    size_t off = 0;
    while(off < r.size()){
        ssize_t n = write(fd, r.data() + off, r.size() - off);
        if(n <= 0) return;
        off += n;
    }
}
void sendJson(int fd, int code, const string& json){ sendResp(fd, code, "application/json", json); }

//run a program (absolute path in argv[0], no shell), return stdout (max 64KB)
string run(const vector<string>& argv){
    int p[2];
    if(pipe(p) < 0) return "";
    pid_t pid = fork();
    if(pid < 0){ close(p[0]); close(p[1]); return ""; }
    if(pid == 0){
        dup2(p[1], 1);
        int nul = open("/dev/null", O_WRONLY);
        if(nul >= 0) dup2(nul, 2);
        for(int fd = 3; fd < 256; fd++) close(fd);
        vector<char*> a;
        for(const string& s : argv) a.push_back(const_cast<char*>(s.c_str()));
        a.push_back(nullptr);
        execv(a[0], a.data());
        _exit(127);
    }
    close(p[1]);
    string out; char b[1024]; ssize_t n;
    while((n = read(p[0], b, sizeof b)) > 0) if(out.size() < 65536) out.append(b, n);
    close(p[0]);
    waitpid(pid, nullptr, 0);
    if(out.size() > 65536) out.resize(65536);
    return out;
}

string jsonEscape(const string& s){
    string o;
    for(unsigned char c : s){
        if(c == '"' || c == '\\'){ o += '\\'; o += c; }
        else if(c < 0x20){ char b[8]; snprintf(b, sizeof b, "\\u%04x", c); o += b; }
        else o += c;
    }
    return o;
}

string urlDecode(const string& s){
    string o;
    for(size_t i = 0; i < s.size(); i++){
        if(s[i] == '+') o += ' ';
        else if(s[i] == '%' && i + 2 < s.size() && isxdigit((unsigned char)s[i+1]) && isxdigit((unsigned char)s[i+2])){
            o += (char)stoi(s.substr(i + 1, 2), nullptr, 16);
            i += 2;
        } else o += s[i];
    }
    return o;
}

string formField(const string& body, const string& key){
    size_t pos = 0;
    while(pos <= body.size()){
        size_t amp = body.find('&', pos);
        if(amp == string::npos) amp = body.size();
        string pair = body.substr(pos, amp - pos);
        size_t eq = pair.find('=');
        if(eq != string::npos && urlDecode(pair.substr(0, eq)) == key) return urlDecode(pair.substr(eq + 1));
        pos = amp + 1;
    }
    return "";
}

bool isLoopback(int fd){
    sockaddr_storage ss{}; socklen_t len = sizeof ss;
    if(getpeername(fd, (sockaddr*)&ss, &len) < 0) return false;
    if(ss.ss_family == AF_INET) return (ntohl(((sockaddr_in*)&ss)->sin_addr.s_addr) >> 24) == 127;
    if(ss.ss_family == AF_INET6) return IN6_IS_ADDR_LOOPBACK(&((sockaddr_in6*)&ss)->sin6_addr);
    return false;
}

string trim(const string& s){
    size_t a = s.find_first_not_of(" \t\r\n");
    if(a == string::npos) return "";
    return s.substr(a, s.find_last_not_of(" \t\r\n") - a + 1);
}

//first /sys/class/net entry that has a "wireless" subdirectory
string detectWifi(){
    DIR* d = opendir("/sys/class/net");
    if(!d) return "";
    string found;
    while(dirent* e = readdir(d)){
        string n = e->d_name; struct stat st;
        if(n[0] != '.' && stat(("/sys/class/net/" + n + "/wireless").c_str(), &st) == 0 && S_ISDIR(st.st_mode)){ found = n; break; }
    }
    closedir(d);
    return found;
}

//run wpa_cli on the wifi interface
string wpa(const vector<string>& args){
    vector<string> a = {"/usr/sbin/wpa_cli", "-i", IFACE};
    a.insert(a.end(), args.begin(), args.end());
    return run(a);
}

//value of "key=" line in wpa_cli status output
string wpaVal(const string& out, const string& key){
    istringstream in(out); string line;
    while(getline(in, line)) if(line.compare(0, key.size() + 1, key + "=") == 0) return trim(line.substr(key.size() + 1));
    return "";
}

string wifiIp(){ return IFACE.empty() ? "" : wpaVal(wpa({"status"}), "ip_address"); }

//Content-Length from a lowercased header block, 0 if absent/invalid
size_t contentLength(string head){
    for(char& c : head) c = tolower((unsigned char)c);
    size_t p = head.find("\r\ncontent-length:");
    if(p == string::npos) return 0;
    try { return stoul(head.substr(p + 17)); } catch(...) { return 0; }
}

//read headers (+ body for POST) into req; returns 0 ok, else HTTP status
int readRequest(int fd, string& req){
    size_t need = 0; bool haveHdr = false;
    while(true){
        if(!haveHdr){
            size_t h = req.find("\r\n\r\n");
            if(h != string::npos){
                haveHdr = true; h += 4; need = h;
                if(req.compare(0, 5, "POST ") == 0) need += contentLength(req.substr(0, h));
                if(need > MAXREQ) return 413;
            }
        }
        if(haveHdr && req.size() >= need) return 0;
        char b[2048];
        ssize_t n = read(fd, b, min(sizeof b, MAXREQ + 1 - req.size()));
        if(n <= 0) return 400;
        req.append(b, n);
        if(req.size() > MAXREQ) return 413;
    }
}

string handleNetworks(){
    istringstream in(wpa({"scan_results"})); string line;
    map<string, pair<int, bool>> best; // ssid -> (signal, secure)
    getline(in, line); // header
    while(getline(in, line)){
        vector<string> f; size_t pos = 0, t;
        while((t = line.find('\t', pos)) != string::npos){ f.push_back(line.substr(pos, t - pos)); pos = t + 1; }
        f.push_back(line.substr(pos));
        if(f.size() < 5 || f[4].empty() || f[4].find("\\x00") != string::npos || f[4].find('\0') != string::npos) continue;
        int sig; try { sig = stoi(f[2]); } catch(...) { continue; }
        bool sec = f[3].find("WPA") != string::npos || f[3].find("WEP") != string::npos || f[3].find("SAE") != string::npos;
        auto it = best.find(f[4]);
        if(it == best.end() || sig > it->second.first) best[f[4]] = {sig, sec};
    }
    vector<pair<string, pair<int, bool>>> v(best.begin(), best.end());
    sort(v.begin(), v.end(), [](auto& a, auto& b){ return a.second.first > b.second.first; });
    if(v.size() > 30) v.resize(30);
    // shortcut: wpa_cli escapes non-ASCII SSIDs as \xNN, so those display escaped and may fail to connect; decode if anyone hits it.
    string o = "[";
    for(size_t i = 0; i < v.size(); i++)
        o += string(i ? "," : "") + "{\"ssid\":\"" + jsonEscape(v[i].first) + "\",\"signal\":" + to_string(v[i].second.first) +
             ",\"secure\":" + (v[i].second.second ? "true" : "false") + "}";
    return o + "]";
}

void handleConnect(int fd, const string& body){
    string ssid = formField(body, "ssid"), psk = formField(body, "psk");
    bool pskOk = psk.empty() || (psk.size() >= 8 && psk.size() <= 63 && all_of(psk.begin(), psk.end(), [](unsigned char c){ return c >= 0x20 && c <= 0x7e; }));
    if(ssid.empty() || ssid.size() > 32) return sendJson(fd, 400, "{\"ok\":false,\"error\":\"ssid must be 1-32 bytes\"}");
    if(!pskOk) return sendJson(fd, 400, "{\"ok\":false,\"error\":\"password must be empty or 8-63 printable ASCII\"}");

    string id = trim(wpa({"add_network"}));
    if(id.empty() || id.find_first_not_of("0123456789") != string::npos) return sendJson(fd, 500, "{\"ok\":false,\"error\":\"add_network\"}");

    string hex; char h[3];
    for(unsigned char c : ssid){ snprintf(h, sizeof h, "%02x", c); hex += h; } // hex avoids all quoting issues
    // newest choice wins via priority; no select_network, so a wrong password makes wpa_supplicant
    // temp-disable the new network and fall back to the previous one instead of stranding the TV offline
    vector<pair<string, vector<string>>> steps = {
        {"set ssid", {"set_network", id, "ssid", hex}},
        {psk.empty() ? "set key_mgmt" : "set psk", psk.empty() ? vector<string>{"set_network", id, "key_mgmt", "NONE"}
                                                                : vector<string>{"set_network", id, "psk", "\"" + psk + "\""}},
        {"set priority", {"set_network", id, "priority", to_string(stoi(id) + 1)}},
        {"enable_network", {"enable_network", id}},
        {"reassociate", {"reassociate"}}};
    // shortcut: runtime-only (netplan regenerates the wpa conf at boot); networks added here are lost on reboot.
    for(auto& s : steps){
        if(trim(wpa(s.second)) != "OK"){
            wpa({"remove_network", id});
            return sendJson(fd, 500, "{\"ok\":false,\"error\":\"" + s.first + "\"}");
        }
    }
    sendJson(fd, 200, "{\"ok\":true}");
}

//handle one connection; returns a systemctl action to run after the socket is closed ("" normally)
string handle(int fd){
    string req;
    int err = readRequest(fd, req);
    if(err) { sendResp(fd, err, "text/plain", err == 413 ? "Too Large" : "Bad Request"); return ""; }

    size_t sp1 = req.find(' '), sp2 = req.find(' ', sp1 + 1);
    if(sp1 == string::npos || sp2 == string::npos){ sendResp(fd, 400, "text/plain", "Bad Request"); return ""; }
    string method = req.substr(0, sp1), path = req.substr(sp1 + 1, sp2 - sp1 - 1);
    string body = req.substr(req.find("\r\n\r\n") + 4);
    path = path.substr(0, path.find('?'));
    // "//etc/x" would become an absolute path
    if(path.find("..") != string::npos || path.compare(0, 2, "//") == 0){ sendResp(fd, 403, "text/plain", "Forbidden"); return ""; }

    if(path.compare(0, 5, "/api/") == 0){
        static const map<string, string> routes = {
            {"/api/temp", "GET"}, {"/api/wifi/status", "GET"}, {"/api/wifi/scan", "POST"}, {"/api/wifi/networks", "GET"},
            {"/api/wifi/connect", "POST"}, {"/api/system", "GET"}, {"/api/power", "POST"}};
        auto r = routes.find(path);
        if(r == routes.end()){ sendJson(fd, 404, "{\"error\":\"not found\"}"); return ""; }
        if(r->second != method){ sendJson(fd, 405, "{\"error\":\"method not allowed\"}"); return ""; }
        bool wifi = path.compare(0, 10, "/api/wifi/") == 0;
        if(wifi && IFACE.empty()){ sendJson(fd, 503, "{\"error\":\"no wifi\"}"); return ""; }
        if(r->second == "POST" && !isLoopback(fd)){ sendJson(fd, 403, "{\"error\":\"forbidden\"}"); return ""; }

        if(path == "/api/temp"){
            string t = readFile("/sys/class/thermal/thermal_zone0/temp");
            try {
                char buf[50];
                snprintf(buf, sizeof buf, "{\"temp\": %.1f}", stof(t) / 1000.0);
                sendJson(fd, 200, buf);
            } catch(...) { sendJson(fd, 500, "{\"error\":\"no temp\"}"); }
        } else if(path == "/api/wifi/status"){
            string o = wpa({"status"});
            sendJson(fd, 200, "{\"state\":\"" + jsonEscape(wpaVal(o, "wpa_state")) + "\",\"ssid\":\"" + jsonEscape(wpaVal(o, "ssid")) +
                              "\",\"ip\":\"" + jsonEscape(wpaVal(o, "ip_address")) + "\"}");
        } else if(path == "/api/wifi/scan"){
            string o = trim(wpa({"scan"}));
            sendJson(fd, 200, o == "OK" || o == "FAIL-BUSY" ? "{\"ok\":true}" : "{\"ok\":false}");
        } else if(path == "/api/wifi/networks"){
            sendJson(fd, 200, handleNetworks());
        } else if(path == "/api/wifi/connect"){
            handleConnect(fd, body);
        } else if(path == "/api/system"){
            char host[256] = ""; gethostname(host, sizeof host - 1);
            double up = 0; long tot = 0, avail = 0; char load[32] = "0";
            if(FILE* f = fopen("/proc/uptime", "r")){ if(fscanf(f, "%lf", &up) != 1) up = 0; fclose(f); }
            if(FILE* f = fopen("/proc/loadavg", "r")){ if(fscanf(f, "%31s", load) != 1) load[0] = 0; fclose(f); }
            istringstream mi(readFile("/proc/meminfo")); string line;
            while(getline(mi, line)){
                if(line.compare(0, 9, "MemTotal:") == 0) tot = atol(line.c_str() + 9);
                else if(line.compare(0, 13, "MemAvailable:") == 0) avail = atol(line.c_str() + 13);
            }
            sendJson(fd, 200, "{\"hostname\":\"" + jsonEscape(host) + "\",\"uptime\":" + to_string((long)up) + ",\"memTotalMB\":" + to_string(tot / 1024) +
                              ",\"memAvailMB\":" + to_string(avail / 1024) + ",\"load\":\"" + jsonEscape(load) + "\",\"ip\":\"" + jsonEscape(wifiIp()) + "\"}");
        } else { // /api/power
            string a = formField(body, "action");
            if(a != "reboot" && a != "poweroff"){ sendJson(fd, 400, "{\"ok\":false,\"error\":\"bad action\"}"); return ""; }
            sendJson(fd, 200, "{\"ok\":true}");
            return a;
        }
        return "";
    }

    if(method != "GET"){ sendResp(fd, 405, "text/plain", "Method Not Allowed"); return ""; }
    string file = path.size() > 1 ? path.substr(1) : "index.html";
    string content = readFile(file);
    if(content.empty()) sendResp(fd, 404, "text/plain", "Not Found");
    else sendResp(fd, 200, getMimeType(file), content);
    return "";
}

int main(){
    signal(SIGPIPE, SIG_IGN);
    IFACE = detectWifi();

    //create socket
    int server_fd = socket(AF_INET, SOCK_STREAM, 0);
    int opt = 1;
    setsockopt(server_fd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));//prevent addres in use error

    //conf port and address
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = INADDR_ANY;
    address.sin_port = htons(PORT);

    //bind & listen
    bind(server_fd, (struct sockaddr*)&address, sizeof(address));
    listen(server_fd, 3);

    cout<<"TV server is running on port "<<PORT<<" (wifi: "<<(IFACE.empty() ? "none" : IFACE)<<")..."<<endl;

    //infinte loop for UI
    while(true){
        int new_socket = accept(server_fd, nullptr, nullptr);
        if(new_socket < 0) continue;
        timeval tv{5, 0}; // a stalled client must not block the single-threaded loop forever
        setsockopt(new_socket, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
        string action = handle(new_socket);
        close(new_socket);
        if(!action.empty()) run({"/usr/bin/systemctl", action});
    }
    return 0;
}
