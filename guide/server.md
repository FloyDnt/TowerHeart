# The protocol server

`thcli serve` lets a client program drive the tool over the Model Context Protocol. The client starts the
server as a child process and talks to it on its standard streams; every form of the command table is a
tool the client may call, and each call runs the line of that form as a child process of the server, the
way it would run typed into a console with `--json`. What the client gets back is the JSON document of the
line.

## Starting it

```powershell
thcli serve <game root> [--read <folder>]... [--max-result <bytes>] [--timeout <seconds>]
thcli serve <game root> --work <folder> [--read <folder>]... [--max-result <bytes>] [--timeout <seconds>]
```

A client program is told the command (the full path of `thcli.exe`) and its arguments, for example
`serve D:\Games\Overlord --work D:\Mods\work`, and starts the server itself. The server reads one JSON-RPC
message a line on stdin and writes one a line on stdout, UTF-8, each line ended by a line feed (a carriage
return in front of it is dropped from what it reads); the log of the tool goes to stderr. When stdin ends the
server finishes the calls it has taken and ends with 0, so a file of requests piped in is answered as a
batch. `thcli help serve` prints the forms. The server opens no socket and starts nothing but its own
executable.

The server is bound to one installation, `<game root>`, a folder that holds `Resources`. The options:

| option | what it does |
|---|---|
| `--work <folder>` | the folder the calls write into and may read from. Without it the forms that write are no tools. It may neither lie in the game root nor hold it; the server refuses to start then. |
| `--read <folder>` | a folder the calls may read files under besides the game root and the work folder, such as the folder of a save slot; once per folder |
| `--max-result <bytes>` | the largest JSON document a call may answer with; 262 144 unless given |
| `--timeout <seconds>` | how long the line of one call may run; 600 unless given |

A wrong call of `serve` itself ends with 2 and its usage on stderr, as any other command; a folder that is not
there, a game root without `Resources` or a work folder that overlaps the game root ends it with 1. `serve`
takes no `--json`: its stdout carries the messages.

## The messages

The server answers `initialize`, `ping`, `tools/list` and `tools/call`, and takes the notifications
`notifications/initialized` and `notifications/cancelled`; any other notification is passed by.

- `initialize` answers the revision the client asks for when it is `2025-11-25`, `2025-06-18`, `2025-03-26`
  or `2024-11-05`, and `2025-11-25` for any other. Its capabilities name `tools` alone; `serverInfo` is the
  name `towerheart` and the version of the tool; `instructions` say in three sentences what the tools are and
  how a path is written.
- `ping` answers an empty result, also before `initialize`.
- `tools/list` answers every tool in one page, in the order of the help.
- `tools/call` runs one tool; see below.

An id comes back as it was sent, a number as that number. The errors of the protocol:

| code | when |
|---|---|
| -32700 | a line that is no JSON, or not UTF-8; the id is null |
| -32600 | an array (a batch is not taken: one message a line), an object that is no request (no `jsonrpc` `"2.0"`, no method, an id that is neither a string nor a number), or a request other than `initialize` and `ping` before `initialize` |
| -32601 | a method the server does not know |
| -32602 | a tool the server does not have, a call without the name of a tool or with arguments that are no object, a cursor in `tools/list` |

Everything else the server has to say about a call is the result of that call (below), which a client reads
and mends its call from.

## The tools and their inputs

Every form of every command but those of `help` and of `serve` is a tool: 35 without `--work`, 59 with it.
The name of a tool is the id of its form with every character other than a letter, a digit, `_` and `-`
turned into `_`: `lab.set.walk` is `lab_set_walk`, `texture.add` is `texture_add`. The description of a tool
is the description of its form, its usage, the groups of options of which exactly one is given, and whether
it writes; a tool that only reads says so in its annotations.

The input of a tool is an object with a property for each argument and each option of its form, named the
same way (`pack|file.8ld` is `pack_file_8ld`, `key A` is `key_A`, `--picture-size` is `picture-size`); no
other property is taken. `texture_add` has an argument and an option both called `chunk`: the argument is
`chunk`, the option `chunk_option`. The required ones are those the form requires. By the kind of the value:

| kind | property |
|---|---|
| flag | a boolean; true gives the option, false leaves it out. A flag the form needs has to be true. |
| number | an integer, or a string the command line reads as a number (`"0x10"`, `"-1"`) |
| choice | a string, one of the values the schema lists; the command line reads it, case aside |
| text | a string, as given, an empty one too |
| file, file-or-root | a path read (below) |
| out-file, out-folder | a path written (below) |
| a repeatable option | an array of its values, one at least |

The installation is no input. An argument that is the game root, and an option of that kind a form needs
(`map.csv --root`, `mod --game`), are given by the server. An option of that kind a form may be given (`--root`
of `map`, `cutscene`, `model`, `effect`, `action`, `layout`) is a boolean: true gives the game root of the
server. A `--cache` option is a boolean too: true gives the folder `cache` below the work folder, and it is
refused without one. A file-or-root left out is the game root. `--json` is always given and is no property.
Two options of one group, or none of them, are refused by the command line itself, as typed.

The line is made by the rules of the command line: a value goes behind its option as `--name=value`, so a
value that starts with dashes stays a value; a repeatable option is given once for each item; a flag that is
false is left out; when an argument starts with a dash the arguments follow `--`.

## Paths

A value of a path kind is one of:

- `game:<path>`: below the game root;
- `work:<path>`: below the work folder;
- a relative path: below the game root when it is read, below the work folder when it is written;
- an absolute path.

The path is made absolute and its links and junctions are followed as far as it exists. A path read has to
lie under the game root, the work folder or a folder of `--read`; a path written under the work folder;
case aside. Refused before any line runs, with the kind `path`: a path outside those folders, `..` that climbs
out of them, a path of another drive, a path relative to a drive or to the root of one (`C:file`, `\file`),
the device namespace (`\\.\`, `\\?\`), a device name in any part of the path (`NUL`, `con.txt`, `COM1`,
`LPT9`), a stream (`file.txt:name`), a wildcard, an empty path, `work:` without a work folder. The guard of
the command line that never writes into the game stays behind all this.

## The result and the kinds of error

The result of `tools/call` is one text block: the JSON document of the line as it printed it (its line ends a
line feed alone), and `isError` true when the line did not end with 0. That document is what `thcli ... --json`
prints, also its error document: `usage`, `failed` or `internal`.

What the server itself refuses or finds about a call is a result of the same shape, `{"error": {"kind",
"message"}}`, with `isError` true; the message says what to mend:

| kind | when |
|---|---|
| `arguments` | a property the tool does not have, a required one missing, a value of the wrong type, a number that is none, a flag the form needs given false, an empty array, an optional argument left out in front of one given, a NUL character |
| `path` | a path refused (above), a cache without a work folder |
| `too-large` | the document of the line is longer than `--max-result`; what the line wrote is written |
| `timed-out` | the line ran past `--timeout` and was ended; a file it was writing may be cut short |
| `child` | the line could not be started, or it ended without one JSON document on stdout (a crash): the message gives its exit code and the end of its stderr |

## The limits

- One call runs at a time, in the order the calls came; the others wait. `ping`, `tools/list` and a
  cancellation are answered while a call runs. `notifications/cancelled` for the call that runs ends its
  line, for one that waits takes it out; neither gets a reply.
- The document of a call is at most `--max-result` bytes. Most lines print a few kilobytes; the entities of a
  large map print more than a megabyte, so a call that asks for them needs a larger limit or a narrower
  line.
- A line runs at most `--timeout` seconds. A line that runs as a child ends with the server: it never outlives
  it, and it never holds the streams of the server; what it prints reaches the client only as the result of
  its call.

## What it does not do

- It offers tools and nothing else: no resources, no structured content beside the text, no progress
  notifications, no list of tools that changes while it runs.
- It speaks on its standard streams only: no network transport.
- It runs nothing but the lines of its own executable, and no line inside the server itself.
- It holds to the folders the values of the kinds file, file-or-root, out-file and out-folder alone. A text
  that names a file is passed as it is: `texture --from <pack|chunk>` takes a pack by its path, and the record
  of `lab tree`, `lab hex`, `lab set`, `lab copy` and `lab remove` (`<file>|<chunk>`) a copy by its full path,
  wherever it lies. Such a line only reads that file; what it writes still lies under the work folder.
