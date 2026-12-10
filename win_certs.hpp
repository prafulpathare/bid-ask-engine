#pragma once
// Loads the Windows system "ROOT" certificate store into an OpenSSL SSL_CTX*
// (pass ssl::context::native_handle()). OpenSSL on Windows has no CA bundle
// of its own, so without this every TLS connection fails verification.
void load_windows_root_certs(void* ssl_ctx);
