# SPDX-License-Identifier: GPL-3.0-only
@0xc3af8fa82057cd9b;
using Cxx = import "/capnp/c++.capnp";
$Cxx.namespace("logweaver::impl::rpc::wire");
struct Uuid { high @0 :UInt64; low @1 :UInt64; }
struct DatabaseState { databaseId @0 :Uuid; lastIngestionId @1 :Int64; }
enum Category {
  syntax @0; semantic @1; binding @2; unsupported @3; coordinates @4;
  mismatch @5; limit @6; missing @7; range @8; database @9; cancelled @10;
}
struct Error {
  category @0 :Category; code @1 :UInt32; message @2 :Text;
  begin @3 :UInt64; end @4 :UInt64; line @5 :UInt64; column @6 :UInt64;
  navigation @7 :Bool; expected @8 :Text;
}
struct Outcome { union { ok @0 :Void; error @1 :Error; } }
enum Scalar {
  boolean @0; integer @1; real @2; text @3; binary @4; uuid @5;
  timestamp @6; duration @7; date @8; timeOfDay @9; severity @10;
}
struct Type {
  nullable @0 :Bool;
  union { scalar @1 :Scalar; tuple @2 :List(Type); list @3 :Type; }
}
struct Date { year @0 :Int32; month @1 :UInt32; day @2 :UInt32; }
struct Value {
  union {
    null @0 :Void; boolean @1 :Bool; integer @2 :Int64; real @3 :Float64;
    text @4 :Data; binary @5 :Data; uuid @6 :Uuid; timestamp @7 :Int64;
    duration @8 :Int64; date @9 :Date; timeOfDay @10 :Int64; severity @11 :UInt8;
    tuple @12 :List(Value); list @13 :List(Value);
  }
}
struct Parameter { name @0 :Text; type @1 :Type; value @2 :Value; }
struct Input { program @0 :Text; navigation @1 :Text; parameters @2 :List(Parameter); }
struct Start {
  history @0 :DatabaseState; now @1 :Int64; minutes @2 :Int16;
  upper @3 :Int64;
}
struct Position { id @0 :Int64; }
struct Coordinates {
  start @0 :Start; position @1 :Position; acknowledged @2 :Int64;
  remaining @3 :UInt64;
}
struct QueryRequest {
  input @0 :Input; limit @1 :UInt64; descending @2 :Bool;
  union {
    initial @3 :Int16; history @4 :Coordinates; increment @5 :Coordinates;
    retryHistory @6 :Coordinates; retryIncrement @7 :Coordinates;
  }
}
struct EventIndexEntry { ingestionId @0 :Int64; utcNs @1 :Int64; }
struct QueryBlock { start @0 :Start; entries @1 :List(EventIndexEntry); }
enum Status { exhausted @0; morePages @1; }
interface QueryReceiver {
  push @0 (block :QueryBlock) -> stream;
  finish @1 (block :QueryBlock, status :Status) -> () $Cxx.allowCancellation;
  drain @2 () -> () $Cxx.allowCancellation;
}
struct Offset { union { unknown @0 :Void; minutes @1 :Int16; } }
struct Event {
  ingestionId @0 :Int64; storageId @1 :Uuid; counter @2 :Int64;
  recordCrc @3 :UInt32; ring @4 :Int64; received @5 :Int64;
  timeBase @6 :Int64; monotonic @7 :Int64; time @8 :Int64;
  hostname @9 :Data; process @10 :Data; pid @11 :Int64; tid @12 :Int64;
  severity @13 :UInt8; tag @14 :Data; message @15 :Data;
  format @16 :Data; size @17 :UInt64; offset @18 :Offset;
}
struct Slot { union { missing @0 :Void; event @1 :Event; } }
struct EventsResult { union { events @0 :List(Slot); error @1 :Error; } }
struct Range { ingestionId @0 :Int64; offset @1 :UInt64; length @2 :UInt64; }
struct Attachment { total @0 :UInt64; offset @1 :UInt64; bytes @2 :Data; }
struct AttachmentResult { union { chunk @0 :Attachment; error @1 :Error; } }
interface DatabaseObserver { changed @0 (state :DatabaseState) -> (); }
interface Subscription { unsubscribe @0 () -> (); }
# Holds the server delivery reservation for the result lifetime.
interface Delivery {}
# A new interface ID rejects pre-index peers before any query can run.
interface LogReader @0xdcfd1a4b310d5454 $Cxx.allowCancellation {
  query @0 (request :QueryRequest, receiver :QueryReceiver) -> (result :Outcome);
  getEvents @1 (ids :List(Int64)) -> (result :EventsResult, delivery :Delivery);
  readAttachment @2 (request :Range) -> (result :AttachmentResult, delivery :Delivery);
  validate @3 (request :Input) -> (result :Outcome);
  getState @4 () -> (state :DatabaseState, error :Error);
  observe @5 (observer :DatabaseObserver) -> (subscription :Subscription);
}
