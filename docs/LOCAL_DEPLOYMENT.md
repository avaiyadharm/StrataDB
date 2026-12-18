# Local Studio deployment

The container runs the standalone server, Studio, and optionally three native replicas in one network namespace. Only the HTTPS gateway is published on host loopback. The standalone SQL database and replicated database are separate. Native SQL, replica clients and UDP peers trust the local environment and use loopback. Keep the container on a dedicated Compose network. General multi-host operation is outside this setup.

## Local credentials

Use a fresh directory outside the repository. The example needs OpenSSL with the `-addext` option. Use a trusted terminal and store the generated credentials in a password manager. The local certificate covers 127.0.0.1.

```sh
export STRATADB_SECRETS="$(mktemp -d)"
(
  umask 077
  openssl req -x509 -newkey rsa:2048 -nodes -days 7 -subj /CN=127.0.0.1 \
    -addext subjectAltName=IP:127.0.0.1 \
    -keyout "$STRATADB_SECRETS/key.pem" -out "$STRATADB_SECRETS/cert.pem"
  printf 'studio:%s\n' "$(openssl rand -hex 24)" > "$STRATADB_SECRETS/credentials"
)
```

The container runs as UID and GID 10001. Grant that identity read access to the mounted files and traversal of the directory. On Linux with POSIX ACL support use the following commands.

```sh
setfacl -m u:10001:rx "$STRATADB_SECRETS"
setfacl -m u:10001:r "$STRATADB_SECRETS"/*
```

The gateway requires the certificate, private key and single-line username/password file together. HTTP Basic credentials travel over TLS 1.2 or newer. Studio only exposes read operations. The optional unauthenticated native demo remains limited to loopback on a trusted host.

## Run

For standalone mode leave `STRATADB_CLUSTER_ID` unset. To enable the replica processes, generate a UUID once and retain it for the lifetime of the data volume.

```sh
export STRATADB_CLUSTER_ID="$(python3 -c 'import uuid; print(uuid.uuid4())')"
docker compose config -q
docker compose up --build -d
docker compose ps
docker compose exec database python3 local.py health
docker compose restart
docker compose exec database python3 local.py health
docker compose down
```

Wait for the service to become healthy before each probe. Open https://127.0.0.1:7410 using the generated certificate as a trusted local certificate. The health probe verifies the certificate, authenticates, checks SQL telemetry and, in cluster mode, checks for one elected leader. The named volume retains the standalone database and separate member directories across restarts. Keep the same cluster UUID when restarting. Use `docker compose exec database stratadb_remote 7432` for standalone SQL.

## Host verification

With ports 7410, 7432, 17431–17433 and 18431–18433 free, run the disposable smoke test from the repository root.

```sh
make https
```

This runs the supervisor directly with private temporary credentials, exercises both credential rejection and authenticated health checks, and restarts the SQL server and three replicas. The host test and Compose configuration check passed locally. Container execution needs a running Docker daemon and verification of mounted file permissions on the target host.

## Interactive HTTPS check

The 9decb52 host check used a disposable database, a temporary certificate for 127.0.0.1 and a client trust store scoped to that certificate. Missing and incorrect credentials both returned 401 with a Basic challenge for the homepage, telemetry, frame inspection and SQL. Correct credentials returned 200, including row 42 from the seeded table. The browser stopped at ERR_CERT_AUTHORITY_INVALID before a login prompt. No warning was bypassed.

To finish the interactive check, stop any warehouse demo on port 7410. Use the private directory above with a matching certificate and key issued by a development CA already trusted by your test browser and valid for IP 127.0.0.1. Keep the password in a password manager. If the browser reports a certificate problem, stop and correct trust or the IP identity first.

From the repository root in the same shell run the following. This creates new local data outside the checkout.

```sh
make build
export STRATADB_DATA="$(mktemp -d)"
export STRATADB_CONTAINER=0
unset STRATADB_CLUSTER_ID
PATH="$PWD/build-release:$PATH" python3 deploy/local.py
```

In a second terminal seed that disposable server using `python3 tests/deployment_probe.py seed single` from the same checkout. This assumes the test supervisor owns port 7432. Never run the seed against an existing database.

1. Open https://127.0.0.1:7410 in a fresh browser profile. Cancel the prompt and check for 401 in the Network panel. Repeat with a wrong password.
2. Sign in as studio using the temporary password. Run `SELECT id FROM durable` and expect 42. Open Engine → Buffer frames and inspect a resident frame.
3. Reload and record whether credentials were reused. Open the telemetry endpoint in a separate clean profile with no saved passwords. Expect a new challenge before data appears.
4. Basic authentication has no Studio logout endpoint. Browsers may cache credentials across tabs or reloads. Close the isolated profile to end the test. For credential rotation, stop the supervisor, replace the private credentials file and restart. Check the old password is rejected.

Stop the supervisor with Ctrl+C. Retain data only if needed. Keep certificates and passwords outside the project.

## Runtime verification boundaries

[Hosted container verification](https://github.com/avaiyadharm/StrataDB/actions/runs/50033686051/job/154237693342) passed again for `9decb52` in both modes.

[Hosted Linux execution](https://github.com/avaiyadharm/StrataDB/actions/runs/50020459047/job/154192311096) passed at `f444a1f`. The two projects reached healthy status at startup and after restart. The probe checks UID 10001 and file readability. The Dockerfile specifies GID 10001. Invalid credentials and certificate rejection were exercised separately in the host smoke test.

For a local rerun, start Docker Desktop, wait for the engine and use an ordinary terminal from the repository root. Stop any demo using port 7410 first.

```sh
docker context show
docker version
docker info
docker compose version
make docker
```


Run `make docker` on Linux or Docker Desktop for macOS. The underlying script `tests/docker_smoke.sh` uses disposable project names, generated credentials, Linux-only per-user ACLs and separate standalone and clustered volumes. It requires Docker Compose with health waits, OpenSSL, Python and, on Linux, setfacl. Each mode probes mounted files as UID 10001 before startup and checks the loopback port mapping. It checks gateway HTTPS, live native reads, replicated SQL, restart persistence and shutdown. It leaves the named volumes intact. Run it only on an isolated test host with the published port free.

On Docker Desktop for macOS, do not assume Linux ACLs translate across a bind mount. Keep the secret directory private. With STRATADB_SECRETS set and the image built, check access as the configured service identity before startup.

```sh
docker compose run --rm --no-deps database sh -ec '
  id
  test -x /run/stratadb
  for f in cert.pem key.pem credentials; do test -r "/run/stratadb/$f"; done'
```

If this fails, leave the container stopped. Use the host-only supervisor smoke test or a Linux test host. Never grant global read access to the private key. The macOS mount probe and container health have not run locally because the workspace could not access the Docker Desktop socket. The host smoke test additionally rejects missing and malformed credential files and an untrusted certificate. No service needs access to the Docker socket inside the container.
