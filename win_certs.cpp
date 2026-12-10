#ifdef _WIN32
#include <winsock2.h>
#include <windows.h>
#include <wincrypt.h>

// wincrypt.h #defines names that collide with OpenSSL's.
#undef X509_NAME
#undef X509_EXTENSIONS
#undef X509_CERT_PAIR
#undef PKCS7_ISSUER_AND_SERIAL
#undef PKCS7_SIGNER_INFO
#undef OCSP_REQUEST
#undef OCSP_RESPONSE

#include <openssl/ssl.h>
#include <openssl/x509.h>

#include "win_certs.hpp"

#pragma comment(lib, "crypt32.lib")

void load_windows_root_certs(void* ssl_ctx) {
    X509_STORE* store = SSL_CTX_get_cert_store(static_cast<SSL_CTX*>(ssl_ctx));
    HCERTSTORE win_store = CertOpenSystemStoreW(0, L"ROOT");
    if (!win_store) return;

    PCCERT_CONTEXT cert = nullptr;
    while ((cert = CertEnumCertificatesInStore(win_store, cert)) != nullptr) {
        const unsigned char* der = cert->pbCertEncoded;
        X509* x = d2i_X509(nullptr, &der, static_cast<long>(cert->cbCertEncoded));
        if (x) {
            X509_STORE_add_cert(store, x);  // duplicates are harmless
            X509_free(x);
        }
    }
    CertCloseStore(win_store, 0);
}
#endif
