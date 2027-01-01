"""Optional Web Push. Only browser push services receive encrypted alerts."""

import asyncio
import base64
import json
import logging
import re
from urllib.parse import urlsplit

import requests
from cryptography.hazmat.primitives import serialization
from cryptography.hazmat.primitives.asymmetric import ec
from py_vapid import Vapid
from pywebpush import WebPushException, webpush

PROVIDERS = {"fcm.googleapis.com", "updates.push.services.mozilla.com"}


def _decode(value, size):
    if not isinstance(value, str) or not re.fullmatch(r"[A-Za-z0-9_-]+={0,2}", value):
        raise ValueError("Invalid subscription key")
    data = base64.urlsafe_b64decode(value.rstrip("=") + "===")
    if len(data) != size:
        raise ValueError("Invalid key length")
    return data


def validate(endpoint, keys):
    # The endpoint is supplied by the browser. Never give it access to an
    # arbitrary network destination, even for an authenticated viewer.
    if (not isinstance(endpoint, str) or len(endpoint) > 1400
            or not re.fullmatch(r"https://[!-~]+", endpoint) or "\\" in endpoint):
        raise ValueError("Invalid URL")
    url = urlsplit(endpoint)
    if (url.netloc not in PROVIDERS and not re.fullmatch(
            r"[a-z0-9-]+\.push\.apple\.com", url.netloc)):
        raise ValueError("Unsupported push provider")
    if url.fragment or len(url.path) < 2 or not isinstance(keys, dict):
        raise ValueError("Invalid subscription")
    point = _decode(keys.get("p256dh"), 65)
    ec.EllipticCurvePublicKey.from_encoded_point(ec.SECP256R1(), point)
    _decode(keys.get("auth"), 16)
    return {"p256dh": keys["p256dh"], "auth": keys["auth"]}


class _Direct(requests.Session):
    def post(self, *args, **kwargs):
        return super().post(*args, allow_redirects=False, **kwargs)


class Push:
    def __init__(self, folder, contact):
        if not re.fullmatch(r"mailto:[\w.+-]+@[\w.-]+\.[A-Za-z]{2,}", contact, re.ASCII):
            raise ValueError("Use a mailto: address for --push-contact")
        self.contact = contact
        path = folder / "push.key"
        if not path.exists():
            key = ec.generate_private_key(ec.SECP256R1())
            path.touch(mode=0o600, exist_ok=False)
            path.write_bytes(key.private_bytes(serialization.Encoding.PEM,
                                               serialization.PrivateFormat.PKCS8,
                                               serialization.NoEncryption()))
        self.vapid = Vapid.from_pem(path.read_bytes())
        public = self.vapid.public_key.public_bytes(
            serialization.Encoding.X962, serialization.PublicFormat.UncompressedPoint)
        self.public_key = base64.urlsafe_b64encode(public).decode().rstrip("=")
        self.slots = asyncio.Semaphore(4)

    def _send(self, subscription, payload):
        validate(subscription["endpoint"], subscription["keys"])
        with _Direct() as session:
            session.trust_env = False
            try:
                response = webpush(
                    subscription_info=subscription, data=payload,
                    vapid_private_key=self.vapid, vapid_claims={"sub": self.contact},
                    ttl=120, timeout=5, requests_session=session,
                    headers={"Urgency": "high"})
                return response.status_code
            except WebPushException as error:
                return error.response.status_code if error.response is not None else 0

    async def notify(self, history, item):
        # No photo, credentials, internal IP, record link or unlocking capability.
        payload = json.dumps({k: item[k] for k in ("kind", "count", "created_ms")})

        async def deliver(device, subscription):
            async with self.slots:
                try:
                    status = await asyncio.to_thread(self._send, subscription, payload)
                    if status in (404, 410):
                        await asyncio.to_thread(history.unsubscribe, device, subscription["endpoint"])
                    elif not 200 <= status < 300:
                        logging.warning("Web Push failed (status %d)", status)
                except Exception:
                    # Provider errors can include secret endpoint URLs. Never log them.
                    logging.warning("Web Push unavailable for a device")

        devices = await asyncio.to_thread(history.devices)
        await asyncio.gather(*(deliver(*pair) for pair in devices))
