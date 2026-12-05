"""The enrolment service on a local TCP port, standing in for the web server
(which adds the caller's address). Test use only: no TLS."""
import http.server
import sys

sys.path.insert(0, "/enrol")
import enrol
import service


class Handler(service.Handler):
    def do_POST(self):
        del self.headers["X-Client-Address"]
        self.headers["X-Client-Address"] = self.client_address[0]
        super().do_POST()


server = http.server.ThreadingHTTPServer(("127.0.0.1", 8099), Handler)
server.service = enrol.Service("/tmp/devices.lua", "127.0.0.1")
server.limits = service.Limits()
server.serve_forever()
