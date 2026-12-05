"""The enrolment service on a local TCP port, standing in for the web server
(which adds the caller's address). Test use only: no TLS."""
import base64
import http.server
import sys

sys.path.insert(0, "/enrol")
import enrol
import service


class Handler(service.Handler):
    def do_GET(self):
        if self.path != "/device/peers.txt":
            return super().do_GET()
        try:
            user, password = base64.b64decode(
                self.headers.get("Authorization", "")[6:]).decode().split(":", 1)
            self.server.service.list_login(user, password)
        except Exception:
            self.send_response(401)
            self.end_headers()
            return
        body = ("sip:%s@127.0.0.1:5060 Myself\nsip:bob@127.0.0.1:5060 Bob\n" % user).encode()
        self.send_response(200)
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)
        sys.stderr.write("peers served to %s\n" % user)

    def do_POST(self):
        del self.headers["X-Client-Address"]
        self.headers["X-Client-Address"] = self.client_address[0]
        super().do_POST()


server = http.server.ThreadingHTTPServer(("127.0.0.1", 8099), Handler)
server.service = enrol.Service("/tmp/devices.lua", "127.0.0.1")
server.limits = service.Limits()
server.serve_forever()
