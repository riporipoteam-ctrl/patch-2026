#pragma once

#include <algorithm>
#include <cctype>
#include <string>

namespace RR::Config {
    inline std::string Lower(std::string value) {
        std::transform(value.begin(), value.end(), value.begin(),
                       [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        return value;
    }

    // Restricted ASCII hostname grammar shared by URL and transport validation.
    // This deliberately excludes credentials, bracketed IPv6 and trailing-dot
    // aliases; Tachyon's verified parser ultimately consumes numeric IPv4.
    inline bool Host(const std::string& host) {
        if (host.empty() || host.size() > 253 || host.back() == '.') {
            return false;
        }
        size_t start = 0;
        while (start < host.size()) {
            const size_t end = host.find('.', start);
            const size_t length = (end == std::string::npos ? host.size() : end) - start;
            if (!length || length > 63 || host[start] == '-' || host[start + length - 1] == '-') {
                return false;
            }
            for (size_t i = start; i < start + length; ++i) {
                const unsigned char c = host[i];
                if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-')) {
                    return false;
                }
            }
            if (end == std::string::npos) {
                break;
            }
            start = end + 1;
        }
        return true;
    }

    inline bool Endpoint(const std::string& value, std::string& host, std::string& port) {
        const auto split = value.rfind(':');
        if (split == std::string::npos) {
            return false;
        }
        host = Lower(value.substr(0, split));
        port = value.substr(split + 1);
        if (!Host(host) || port.empty() || port.size() > 5 ||
            port.find_first_not_of("0123456789") != std::string::npos) {
            return false;
        }
        const int number = std::stoi(port);
        return number >= 1 && number <= 65535;
    }

    struct Url {
        std::string scheme, host, port;
        size_t authorityStart = 0, authorityEnd = 0;
    };

    // Parse only enough to establish scheme and authority boundaries. Preserve
    // path/query/fragment bytes when rewriting; they may contain signed data.
    // This is not a general browser URL parser: unsupported authorities fail
    // validation instead of being normalized into a different service host.
    inline bool ParseUrl(const std::string& value, Url& url) {
        const auto split = value.find("://");
        if (split == std::string::npos) {
            return false;
        }
        url.scheme = Lower(value.substr(0, split));
        if (url.scheme != "https" && url.scheme != "http" && url.scheme != "wss" && url.scheme != "ws") {
            return false;
        }
        url.authorityStart = split + 3;
        url.authorityEnd = value.find_first_of("/?#", url.authorityStart);
        if (url.authorityEnd == std::string::npos) {
            url.authorityEnd = value.size();
        }
        const auto authority = value.substr(url.authorityStart, url.authorityEnd - url.authorityStart);
        url.port.clear();
        if (authority.find(':') != std::string::npos) {
            return Endpoint(authority, url.host, url.port);
        }
        url.host = Lower(authority);
        return Host(url.host);
    }

    // A suffix match alone would include lookalikes such as notexample.com.
    // Require equality or the separating dot; an empty domain grants no scope.
    inline bool InDomain(const std::string& host, const std::string& domain) {
        return !domain.empty() &&
               (host == domain || (host.size() > domain.size() &&
                                   host.compare(host.size() - domain.size(), domain.size(), domain) == 0 &&
                                   host[host.size() - domain.size() - 1] == '.'));
    }

    struct Network {
        std::string apiHost, serverDomain, cachedServerDomain, roomieRealtimeHost, failoverHost;
        bool disableCertificatePinning = false;
        bool allowUnsignedImages = false;
        // Mid-session failover: when the configured service domain starts
        // failing after launch (quota/block), Patches latches and Rewrite
        // sends future service requests to the single failoverHost instead.
        bool midSessionFailover = true;

        // ApiHost shares the 2025 patch's key. A bare host[:port] replaces only
        // the authority, so the request keeps its scheme as it does there; a
        // full http(s) origin replaces the scheme as well.
        bool ApiOrigin() const {
            return apiHost.find("://") != std::string::npos;
        }

        bool Valid() const {
            Url url;
            const std::string origin = ApiOrigin() ? apiHost : "https://" + apiHost;
            if (!apiHost.empty() &&
                (!ParseUrl(origin, url) || (url.scheme != "https" && url.scheme != "http") ||
                 url.authorityEnd != origin.size())) {
                return false;
            }
            // FailoverHost is a bare host outside the service domain: a host
            // inside it would fail with the domain it is meant to replace,
            // and ns.rec.net is the stock discovery seam Rewrite replaces.
            return (serverDomain.empty() || Host(serverDomain)) &&
                   (apiHost.empty() || serverDomain.empty() || InDomain(url.host, serverDomain)) &&
                   (cachedServerDomain.empty() || Host(cachedServerDomain)) &&
                   (roomieRealtimeHost.empty() || (Host(roomieRealtimeHost) && !serverDomain.empty() &&
                                                   InDomain(roomieRealtimeHost, serverDomain))) &&
                   (failoverHost.empty() ||
                    (Host(failoverHost) && failoverHost != serverDomain && failoverHost != "ns.rec.net" &&
                     !InDomain(failoverHost, serverDomain)));
        }

        static std::string FirstLabel(const std::string& host) {
            const auto dot = host.find('.');
            return dot == std::string::npos ? host : host.substr(0, dot);
        }

        // A request that may move to FailoverHost once failover latches:
        // a service-domain host other than the byte/AI edges. img/cdn bytes
        // stay on the primary domain and ai (Roomie) has no failover route,
        // so neither counts toward the failure streak nor is rewritten.
        bool IsFailoverCandidate(const std::string& value) const {
            Url url;
            if (failoverHost.empty() || !midSessionFailover || !ParseUrl(value, url) ||
                !InDomain(url.host, serverDomain)) {
                return false;
            }
            const std::string label = FirstLabel(url.host);
            return label != "img" && label != "cdn" && label != "ai";
        }

        // Flatten a candidate onto the single failover host, preserving
        // path/query/fragment byte-for-byte (they may carry signed data).
        // The port is dropped: FailoverHost is a bare host. http upgrades
        // to https and ws to wss; wss stays wss.
        bool RewriteFailover(std::string& value) const {
            Url url;
            if (!IsFailoverCandidate(value) || !ParseUrl(value, url)) {
                return false;
            }
            const std::string scheme = (url.scheme == "wss" || url.scheme == "ws") ? "wss" : "https";
            value = scheme + "://" + failoverHost + value.substr(url.authorityEnd);
            return true;
        }

        // ns.rec.net is the stock client's discovery seam, not an operator
        // default. Replace its origin only when configured. Service discovery
        // still supplies other endpoints; cached-domain migration changes only
        // explicitly recognized old hosts, retaining service prefixes and ports.
        // When failover has latched (failedOver), discovery re-runs and every
        // future service request go to FailoverHost instead; that check must
        // precede the current-domain early return below, which would
        // otherwise strand service hosts on the failing domain.
        bool Rewrite(std::string& value, bool failedOver = false) const {
            Url url;
            if (!ParseUrl(value, url)) {
                return false;
            }
            // The 2026 client still requests stock room and user images from
            // img.rec.net. Serve those keys through the maintained image edge;
            // keep the path, query (including signature), and any explicit port.
            if (url.host == "img.rec.net" && (url.scheme == "https" || url.scheme == "http")) {
                const auto authority =
                    "img.recflare.net" + (url.port.empty() ? std::string() : ":" + url.port);
                value.replace(url.authorityStart, url.authorityEnd - url.authorityStart, authority);
                return true;
            }
            // Room thumbnails and room saves share the CDN worker's `room/`
            // namespace. Route the stock CDN host to the configured worker while
            // leaving the asset path and any explicit port untouched.
            if (url.host == "cdn.rec.net" && !serverDomain.empty() &&
                (url.scheme == "https" || url.scheme == "http")) {
                const auto authority =
                    "cdn." + serverDomain + (url.port.empty() ? std::string() : ":" + url.port);
                value.replace(url.authorityStart, url.authorityEnd - url.authorityStart, authority);
                return true;
            }
            if (url.host == "ns.rec.net" && (url.scheme == "https" || url.scheme == "http")) {
                // Latched: RETRY re-discovery must land on the failover host,
                // not back on the failing domain's discovery host.
                if (failedOver && !failoverHost.empty() && midSessionFailover) {
                    value.replace(0, url.authorityEnd, "https://" + failoverHost);
                    return true;
                }
                if (!apiHost.empty()) {
                    if (ApiOrigin()) {
                        value.replace(0, url.authorityEnd, apiHost);
                    } else {
                        value.replace(url.authorityStart, url.authorityEnd - url.authorityStart, apiHost);
                    }
                    return true;
                }
            }
            if (failedOver && RewriteFailover(value)) {
                return true;
            }
            // Current hosts take precedence when the old domain is a parent of
            // the new one; otherwise a fresh URL could be migrated a second time.
            if (InDomain(url.host, serverDomain)) {
                return false;
            }
            if (!serverDomain.empty() && !cachedServerDomain.empty() && cachedServerDomain != serverDomain &&
                InDomain(url.host, cachedServerDomain)) {
                const auto host =
                    url.host.substr(0, url.host.size() - cachedServerDomain.size()) + serverDomain;
                value.replace(url.authorityStart, url.authorityEnd - url.authorityStart,
                              host + (url.port.empty() ? "" : ":" + url.port));
                // A cached-domain URL first seen after the latch migrates
                // onto the failing domain; send it to failover in the same
                // pass instead of stranding this one request there.
                if (failedOver) {
                    RewriteFailover(value);
                }
                return true;
            }
            return false;
        }

        bool Owns(const std::string& value) const {
            Url url;
            // The failover host is owned from startup, before any latch, so
            // certificate compatibility already covers it on the first
            // failed-over request.
            return ParseUrl(value, url) &&
                   (InDomain(url.host, serverDomain) || (!failoverHost.empty() && url.host == failoverHost));
        }
    };

    // Accept only the small .NET RSA public-key shape, with each field once.
    // This avoids general XML features (entities, attributes, nested elements)
    // and explicitly excludes private-key fields. Base64 syntax is checked here;
    // the verified RSA provider performs the actual key import at runtime.
    inline bool PublicKey(const std::string& xml) {
        if (xml.size() > 4096) {
            return false;
        }
        size_t cursor = 0;
        auto skipSpace = [&]() {
            while (cursor < xml.size() && std::isspace(static_cast<unsigned char>(xml[cursor]))) {
                ++cursor;
            }
        };
        auto consume = [&](const std::string& token) {
            skipSpace();
            if (xml.compare(cursor, token.size(), token) != 0) {
                return false;
            }
            cursor += token.size();
            return true;
        };
        if (!consume("<RSAKeyValue>")) {
            return false;
        }
        bool modulus = false, exponent = false;
        for (int i = 0; i < 2; ++i) {
            skipSpace();
            std::string field;
            if (xml.compare(cursor, 9, "<Modulus>") == 0 && !modulus) {
                field = "Modulus";
                modulus = true;
            } else if (xml.compare(cursor, 10, "<Exponent>") == 0 && !exponent) {
                field = "Exponent";
                exponent = true;
            } else {
                return false;
            }
            cursor += field.size() + 2;
            const std::string close = "</" + field + ">";
            const auto end = xml.find(close, cursor);
            if (end == std::string::npos) {
                return false;
            }
            std::string content = xml.substr(cursor, end - cursor);
            content.erase(std::remove_if(content.begin(), content.end(),
                                         [](unsigned char c) { return std::isspace(c); }),
                          content.end());
            if (content.empty() || content.size() % 4 ||
                content.find_first_not_of(
                    "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/=") !=
                    std::string::npos) {
                return false;
            }
            const auto padding = content.find('=');
            if (padding != std::string::npos &&
                (padding < content.size() - 2 ||
                 content.find_first_not_of('=', padding) != std::string::npos)) {
                return false;
            }
            cursor = end + close.size();
        }
        if (!consume("</RSAKeyValue>")) {
            return false;
        }
        skipSpace();
        return modulus && exponent && cursor == xml.size();
    }
}
