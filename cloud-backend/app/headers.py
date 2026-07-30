"""Security response headers.

None of these were set. Individually each is a small thing; together they are
the difference between a browser defending the API and a browser trusting it.

Deliberately not using a third-party middleware: it is a dozen lines, and the
values want to be visible and justified rather than inherited from a default.
"""

from starlette.middleware.base import BaseHTTPMiddleware
from starlette.types import ASGIApp

from .config import settings


class SecurityHeadersMiddleware(BaseHTTPMiddleware):
    def __init__(self, app: ASGIApp, *, hsts: bool | None = None):
        super().__init__(app)
        # HSTS is only meaningful over TLS, and setting it during local HTTP
        # development would pin a browser to https://localhost and break the
        # next person's day. On when a real origin is configured.
        self._hsts = hsts if hsts is not None else settings.is_https_deployment

    async def dispatch(self, request, call_next):
        response = await call_next(request)

        # Stops a browser second-guessing Content-Type. The OTA endpoint serves
        # attacker-supplied bytes as application/octet-stream; without this a
        # browser may sniff and render them.
        response.headers.setdefault("X-Content-Type-Options", "nosniff")

        # This is a JSON API and Swagger UI. Nothing here should ever be
        # framed, so clickjacking has no surface.
        response.headers.setdefault("X-Frame-Options", "DENY")

        # Do not leak API paths (which contain device UIDs) to third parties.
        response.headers.setdefault("Referrer-Policy", "no-referrer")

        # Nothing served needs a camera, a microphone or a location.
        response.headers.setdefault(
            "Permissions-Policy", "geolocation=(), microphone=(), camera=()"
        )

        # /docs needs its CDN scripts, so the strict policy is applied to the
        # API surface only rather than breaking the documentation UI.
        if not request.url.path.startswith(("/docs", "/redoc", "/openapi.json")):
            response.headers.setdefault(
                "Content-Security-Policy",
                "default-src 'none'; frame-ancestors 'none'; base-uri 'none'",
            )

        if self._hsts:
            response.headers.setdefault(
                "Strict-Transport-Security", "max-age=31536000; includeSubDomains"
            )

        return response
