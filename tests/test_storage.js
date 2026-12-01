import * as Storage from "storage";

function check(value, label) {
    if (!value) throw Error(label);
}

const path = scriptArgs[1];
if (!path) throw Error("pass a fresh database path");
let db = Storage.open(path);
check(db && db.root === null, "fresh database");
const node = {name: "Ada"};
node.self = node;
const index = db.createIndex("string");
index.set("a", node);
db.root = {node, index, items: [node]};
db.commit();
db.close();
db = Storage.open(path, false);
check(db.root.node.self === db.root.items[0], "record identity");
check(db.root.index.get("a") === db.root.node, "indexed lookup");
db.close();
print("Storage module passed");
