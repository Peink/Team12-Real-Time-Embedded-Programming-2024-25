"""LAN configuration and one-time, local HTTPS provisioning for the viewer."""

import hashlib
import ipaddress
import json
import os
import secrets
import ssl
from dataclasses import dataclass
from datetime import datetime, timedelta, timezone
from pathlib import Path

from cryptography import x509
from cryptography.hazmat.primitives import hashes, serialization
from cryptography.hazmat.primitives.asymmetric import ec
from cryptography.x509.oid import ExtendedKeyUsageOID, NameOID

NETWORKS = tuple(map(ipaddress.IPv4Network, (
    "10.0.0.0/8", "172.16.0.0/12", "192.168.0.0/16", "127.0.0.0/8"
)))


def interface(value: str) -> ipaddress.IPv4Interface:
    if "/" not in value:
        raise ValueError("Include the Wi-Fi prefix, for example 192.168.1.50/24")
    address = ipaddress.IPv4Interface(value)
    if not any(address.network.subnet_of(n) for n in NETWORKS):
        raise ValueError("Use a private IPv4 subnet or loopback")
    if address.network.prefixlen < 31 and address.ip in (
            address.network.network_address, address.network.broadcast_address):
        raise ValueError("Use the Pi's address, not a network or broadcast address")
    return address


def derive(password: str, salt: bytes) -> bytes:
    return hashlib.scrypt(password.encode(), salt=salt, n=2**15, r=8, p=3,
                          dklen=32, maxmem=64 * 1024 * 1024)


@dataclass(frozen=True)
class Settings:
    lan: ipaddress.IPv4Interface
    salt: bytes
    verifier: bytes

    def verify(self, password: str) -> bool:
        return secrets.compare_digest(self.verifier, derive(password, self.salt))

    @classmethod
    def read(cls, folder: Path):
        data = json.loads((folder / "viewer.json").read_text(encoding="utf-8"))
        return cls(interface(data["lan"]), bytes.fromhex(data["salt"]),
                   bytes.fromhex(data["verifier"]))


def tls_context(folder: Path) -> ssl.SSLContext:
    context = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
    context.minimum_version = ssl.TLSVersion.TLSv1_2
    context.load_cert_chain(folder / "server.pem", folder / "server.key")
    return context


def _issue(folder: Path, host: ipaddress.IPv4Address) -> str:
    """Create a private trust anchor for this viewer only. Never save its signing key."""
    now = datetime.now(timezone.utc)
    authority = ec.generate_private_key(ec.SECP256R1())
    server = ec.generate_private_key(ec.SECP256R1())
    name = x509.Name([x509.NameAttribute(NameOID.COMMON_NAME, f"Team 12 Viewer {host}")])
    subject = x509.Name([x509.NameAttribute(NameOID.COMMON_NAME, str(host))])

    def builder(identity, key, ca):
        return (x509.CertificateBuilder().subject_name(identity).issuer_name(name)
                .public_key(key.public_key()).serial_number(x509.random_serial_number())
                .not_valid_before(now - timedelta(minutes=5))
                .not_valid_after(now + timedelta(days=365))
                .add_extension(x509.BasicConstraints(ca, 0 if ca else None), critical=True)
                .add_extension(x509.KeyUsage(not ca, False, False, False, False,
                                             ca, ca, False, False), critical=True)
                .add_extension(x509.SubjectKeyIdentifier.from_public_key(key.public_key()), False)
                .add_extension(x509.AuthorityKeyIdentifier.from_issuer_public_key(
                    authority.public_key()), False))

    ca = builder(name, authority, True).sign(authority, hashes.SHA256())
    leaf = (builder(subject, server, False)
            .add_extension(x509.SubjectAlternativeName([x509.IPAddress(host)]), False)
            .add_extension(x509.ExtendedKeyUsage([ExtendedKeyUsageOID.SERVER_AUTH]), False)
            .sign(authority, hashes.SHA256()))
    pem = serialization.Encoding.PEM
    (folder / "viewer-ca.crt").write_bytes(ca.public_bytes(pem))
    (folder / "server.pem").write_bytes(leaf.public_bytes(pem))
    (folder / "server.key").write_bytes(server.private_bytes(
        pem, serialization.PrivateFormat.PKCS8, serialization.NoEncryption()))
    return ca.fingerprint(hashes.SHA256()).hex(":").upper()


def initialize(folder: Path, lan: str, password: str) -> str:
    address = interface(lan)
    if not 12 <= len(password) <= 128 or not password.strip():
        raise ValueError("Choose a separate viewer password of 12–128 characters")
    salt = secrets.token_bytes(16)
    data = {"lan": str(address), "salt": salt.hex(), "verifier": derive(password, salt).hex()}
    folder.mkdir(mode=0o700, parents=True, exist_ok=False)
    fingerprint = _issue(folder, address.ip)
    config = folder / "viewer.json"
    config.write_text(json.dumps(data) + "\n", encoding="utf-8")
    if os.name == "posix":
        for path in (config, folder / "server.key"):
            path.chmod(0o600)
    return fingerprint
