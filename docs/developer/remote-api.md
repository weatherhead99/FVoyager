# The remote API

The Python client, `fvoyager-server` and the viewer talk over ZeroMQ, with
messages defined in Protobuf. Any language with ZeroMQ and Protobuf can
drive a viewer the same way.

- **Schema:** `proto/fvoyager/v1/fvoyager.proto` defines every message. A
  `Hello` handshake exchanges protocol versions; unknown fields are ignored,
  so additions do not break older clients.
- **Sockets:** each viewer binds a *command* socket (`ROUTER`; clients use
  `DEALER`) for requests and replies, a *data* socket (`PULL`; clients
  `PUSH`) for streamed images, where newer frames replace ones not yet
  shown, and an *events* socket (`PUB`; clients `SUB`) for notifications.
- **Arrays** travel as multipart messages, a header (dtype, shape, strides,
  byte order, metadata, target) followed by the raw buffers, never encoded
  in Protobuf. Replies use the same encoding, so data comes back the same way.
- **Finding a viewer:** viewers listen on 127.0.0.1 only, and write a
  connection file (ports, name, process, whether it has a window) to a user-only runtime folder;
  `fvoyager.list_viewers()` reads them. Every request carries a per-viewer
  key from that file. Other machines are reached through an SSH tunnel.

The Python package's generated code is committed
(`python/src/fvoyager/_proto/fvoyager_pb2.py`); after changing the
`.proto`, run `python python/tools/generate_proto.py` (the
`python.proto_current` test fails until you do).

The [design notes](../DESIGN.md) (§8) cover targets, settings, events and
the headless server in full.
