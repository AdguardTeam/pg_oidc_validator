// This is  a simple demo/test executable, NOT part of the main pg_oidc_validator plugin.
// Its only function is to execute a single SQL query using a pre obtained OAuth token.
// With this, it is able to:
// * provide a simple test interface for the validator, without relying on the device flow.
//   (e.g. test/get-token.sh can obtain a token without interacting with the user)
// * answering the common user questions of "How can we implement a client that do not rely on the device flow".
#include <libpq-fe.h>

#include <cstdio>
#include <iostream>
#include <span>
#include <string>

namespace {

std::string g_token;

int oauth_hook(PGauthData type, PGconn* /*conn*/, void* data) {
  if (type == PQAUTHDATA_OAUTH_BEARER_TOKEN) {
    auto* request = static_cast<PGoauthBearerRequest*>(data);
    // The buffer stays alive until the process exits.
    request->token = g_token.data();
    request->cleanup = [](PGconn*, PGoauthBearerRequest*) {};
    return 1;
  }

  return 0;
}

}  // namespace

int main(int argc, char** argv) {
  const std::span<char*> args(argv, static_cast<std::size_t>(argc));

  if (args.size() != 4) {
    std::cerr << "Usage: " << args[0] << " <connstring> <sql_query> <access_token>\n";
    return 1;
  }

  const char* connstring = args[1];
  const char* query = args[2];
  g_token = args[3];

  PQsetAuthDataHook(oauth_hook);

  PGconn* conn = PQconnectdb(connstring);

  if (PQstatus(conn) != CONNECTION_OK) {
    std::cerr << "Connection error: " << PQerrorMessage(conn);
    PQfinish(conn);
    return 1;
  }

  PGresult* res = PQexec(conn, query);

  if (PQresultStatus(res) != PGRES_TUPLES_OK) {
    std::cerr << "Query error: " << PQresultErrorMessage(res);
    PQclear(res);
    PQfinish(conn);
    return 1;
  }

  if (PQntuples(res) > 0) {
    const int ncols = PQnfields(res);

    for (int i = 0; i < ncols; i++) {
      if (i > 0) {
        std::cout << '\t';
      }
      std::cout << PQgetvalue(res, 0, i);
    }

    std::cout << '\n';
  }

  PQclear(res);
  PQfinish(conn);
  return 0;
}
