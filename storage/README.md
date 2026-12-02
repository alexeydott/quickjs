# Optional Storage module

Build the interpreter with `make -j4 CONFIG_STORAGE=y qjs` and run the native
suite with `make CONFIG_STORAGE=y test`. This configuration links the C++ DyBase
backend into the CLI. Embedders can register the module with `JS_InstallStorage`
and release its files with `JS_StorageCheckpoint(ctx, 1)` before freeing the
context. Mode zero flushes a pending collection at a safe host boundary.

```js
import * as Storage from "storage";
const db = Storage.open("customers.dbs");
if (!db) throw Error("cannot open customers.dbs");
if (!db.root) db.root = {byName: db.createIndex("string")};
db.root.byName.set("Ada", {name: "Ada"});
db.close();
```

The C++ sources derive from the modified DyBase bundled with
[c-smile/quickjspp at aef8e4e](https://github.com/c-smile/quickjspp/tree/aef8e4e763915c7d3a4046b8047124480c6416e6/storage).
The QuickJS binding reads those record descriptors and stores arrays, object
references and index keys using the same type codes. New empty-string and
undefined fields use zero-length embedded array and map markers. A legacy
zero-length text field reads as null. See the [original Storage API](https://github.com/c-smile/quickjspp/blob/master/storage/doc/README.md)
and [DyBase license](dybase/LICENSE.txt).

The Delphi build defines `QUICKJS_PASCAL` and resolves the backend's C ABI
from the optional architecture-matched Windows DLL or Linux shared library.
Each context installs the module explicitly. A database caches materialized
JavaScript records by OID.
Writable databases checkpoint pending edits after a collection, replace stored
links with lazy properties, and release cache-only records. Explicit close
commits edits, resolves outstanding object links and closes the file. Iterators
hold their own selection of OIDs and require a live database for subsequent reads.
