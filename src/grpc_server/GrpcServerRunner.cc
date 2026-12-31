#include "grpc_server/GrpcServerRunner.h"

#include <grpcpp/server_builder.h>
#include <grpcpp/security/server_credentials.h>
#include <fstream>
#include <sstream>
#include <spdlog/spdlog.h>
#include <stdexcept>

namespace acadia::grpc
{

GrpcServerRunner::GrpcServerRunner(HalServiceImpl& hal_service, ClientServiceImpl& client_service, const NetworkSettings& net)
    : hal_service_(hal_service), client_service_(client_service), net_(net)
{
}

void GrpcServerRunner::start()
{
    ::grpc::ServerBuilder builder;
    if (net_.tls_enabled()) {
        // SEC-013: serve gRPC over TLS when a cert/key is configured.
        ::grpc::SslServerCredentialsOptions ssl;
        ::grpc::SslServerCredentialsOptions::PemKeyCertPair pair;
        {
            std::ifstream kf{net_.tls_key_path}, cf{net_.tls_cert_path};
            std::ostringstream ks, cs;
            ks << kf.rdbuf();
            cs << cf.rdbuf();
            pair.private_key = ks.str();
            pair.cert_chain = cs.str();
        }
        ssl.pem_key_cert_pairs.push_back(pair);
        builder.AddListeningPort(net_.grpc_listen, ::grpc::SslServerCredentials(ssl));
        spdlog::info("gRPC TLS enabled");
    } else {
        builder.AddListeningPort(net_.grpc_listen, ::grpc::InsecureServerCredentials());
    }
    builder.RegisterService(&hal_service_);
    builder.RegisterService(&client_service_);

    // Reuse port, keepalive tuning.
    builder.SetMaxReceiveMessageSize(32 * 1024 * 1024); // 32 MiB
    builder.SetMaxSendMessageSize(32 * 1024 * 1024);

    server_ = builder.BuildAndStart();
    if (!server_) {
        throw std::runtime_error("Failed to start gRPC server on " + net_.grpc_listen);
    }
    spdlog::info("gRPC server listening on {} (HalService + ClientService)", net_.grpc_listen);
    server_->Wait();
}

void GrpcServerRunner::shutdown(std::chrono::seconds deadline)
{
    if (server_) {
        spdlog::info("gRPC server shutting down (deadline {}s)", deadline.count());
        // BUG-051: bound the graceful shutdown so an active board stream cannot
        // hang the process forever.
        server_->Shutdown(std::chrono::system_clock::now() + deadline);
    }
}

} // namespace acadia::grpc
