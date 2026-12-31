// What you type in the address bar does not go to the search engine before Enter, and links on a page are not opened in advance.
pref("browser.search.suggest.enabled", false);
pref("browser.urlbar.suggest.searches", false);
pref("network.prefetch-next", false);
pref("network.dns.disablePrefetch", true);
pref("network.dns.disablePrefetchFromHTTPS", true);
pref("network.http.speculative-parallel-limit", 0);
pref("browser.places.speculativeConnect.enabled", false);
