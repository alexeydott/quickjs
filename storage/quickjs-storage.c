

/*
 * QuickJS C library
 *
 * Copyright (c) 2017-2020 Fabrice Bellard
 * Copyright (c) 2017-2020 Charlie Gordon
 *
 * Permission is hereby granted, free of charge, to any person obtaining a copy
 * of this software and associated documentation files (the "Software"), to deal
 * in the Software without restriction, including without limitation the rights
 * to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
 * copies of the Software, and to permit persons to whom the Software is
 * furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in
 * all copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL
 * THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
 * OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
 * THE SOFTWARE.
 */


#include <limits.h>
#include "dybase/include/dybase.h"
#include "dybase-bind.h"
#include "quickjs-storage.h"

/* A context owns the open handles. Each handle owns one JS reference per
   materialized record. Record addresses and OIDs remain stable until close. */
typedef struct StorageRecord {
    struct StorageRecord *next, *bucket_next;
    JSStorage *db;
    JSValue value;
    dybase_oid_t oid;
} StorageRecord;

struct JSStorage {
    JSStorage *next;
    JSContext *context;
    dybase_storage_t file;
    JSValue owner;
    dybase_oid_t root;
    BOOL writable;
    StorageRecord *records, **tail, *buckets[257];
};

static JSValue storage_fetch(JSContext *ctx, JSStorage *db, dybase_oid_t oid, int kind);

static int storage_error(JSContext *ctx, const char *message)
{
    JS_ThrowTypeError(ctx, "%s", message);
    return -1;
}

static int storage_io(JSContext *ctx)
{
    int error = dybase_take_error();
    if (!error) return 0;
    JS_ThrowInternalError(ctx, "DyBase error %d", error);
    return -1;
}

static JSStorage *storage_handle(JSContext *ctx, JSValueConst value, BOOL write)
{
    JSStorage *db = JS_GetOpaque2(ctx, value, JS_CLASS_STORAGE_HANDLE);
    if (!db) return NULL;
    if (!db->file || (write && !db->writable)) {
        storage_error(ctx, db->file ? "read-only storage" : "storage is closed");
        return NULL;
    }
    return db;
}

static StorageRecord *storage_attach(JSContext *ctx, JSStorage *db, JSValueConst value, dybase_oid_t oid)
{
    StorageRecord *r = js_malloc(ctx, sizeof(*r));
    if (!r) return NULL;
    if (!oid) {
        oid = dybase_allocate_object(db->file);
        if (!oid || storage_io(ctx)) {
            js_free(ctx, r);
            if (!JS_HasException(ctx)) JS_ThrowInternalError(ctx, "cannot allocate record");
            return NULL;
        }
    }
    r->oid = oid;
    r->db = db;
    r->value = JS_DupValue(ctx, value);
    r->next = NULL;
    *db->tail = r;
    db->tail = &r->next;
    unsigned bucket = oid % countof(db->buckets);
    r->bucket_next = db->buckets[bucket];
    db->buckets[bucket] = r;
    JS_VALUE_GET_OBJ(value)->storage_record = r;
    return r;
}

static StorageRecord *storage_record(JSContext *ctx, JSStorage *db, JSValueConst value)
{
    JSClassID id = JS_GetClassID(value);
    if (id != JS_CLASS_OBJECT && id != JS_CLASS_ARRAY && id != JS_CLASS_STORAGE_INDEX) {
        storage_error(ctx, "expected a persistent object or array");
        return NULL;
    }
    StorageRecord *r = JS_VALUE_GET_OBJ(value)->storage_record;
    if (r && r->db != db) {
        storage_error(ctx, "object belongs to another storage");
        return NULL;
    }
    if (!r && id == JS_CLASS_STORAGE_INDEX) {
        storage_error(ctx, "index is closed");
        return NULL;
    }
    return r ? r : storage_attach(ctx, db, value, 0);
}

typedef struct {
    int type, length;
    union { int32_t i; int64_t i64; double number; dybase_oid_t oid; } scalar;
    const void *bytes;
    const char *string;
} StorageField;

static void *storage_data(StorageField *f)
{
    return f->bytes ? (void *)f->bytes : (void *)&f->scalar;
}

static int storage_string(JSContext *ctx, StorageField *f, JSValueConst value)
{
    size_t n;
    f->string = JS_ToCStringLen(ctx, &n, value);
    if (!f->string) return -1;
    if (n > INT_MAX) return storage_error(ctx, "string too large");
    f->type = dybase_chars_type;
    f->bytes = f->string;
    f->length = n;
    return 0;
}

/* Keep quickjspp's date units and epoch on disk. */
#define STORAGE_EPOCH INT64_C(116444736000000)
static int storage_scalar(JSContext *ctx, JSStorage *db, JSValueConst value, StorageField *f)
{
    StorageRecord *r;
    size_t n;
    double ms;
    JSValue exact;
    switch (JS_VALUE_GET_NORM_TAG(value)) {
    case JS_TAG_NULL:
        f->type = dybase_chars_type; /* legacy null */
        break;
    case JS_TAG_UNDEFINED:
        f->type = dybase_map_type; /* empty embedded map, never an object reference */
        break;
    case JS_TAG_BOOL:
        f->type = dybase_bool_type; f->scalar.i = JS_VALUE_GET_BOOL(value); break;
    case JS_TAG_INT:
        f->type = dybase_int_type; f->scalar.i = JS_VALUE_GET_INT(value); break;
    case JS_TAG_FLOAT64:
        f->type = dybase_real_type; f->scalar.number = JS_VALUE_GET_FLOAT64(value); break;
    case JS_TAG_STRING: case JS_TAG_STRING_ROPE:
        if (storage_string(ctx, f, value)) return -1;
        if (!f->length) f->type = dybase_array_type; /* distinguish "" from legacy null */
        break;
    case JS_TAG_BIG_INT: case JS_TAG_SHORT_BIG_INT:
        f->type = dybase_long_type;
        if (JS_ToBigInt64(ctx, &f->scalar.i64, value)) return -1;
        exact = JS_NewBigInt64(ctx, f->scalar.i64);
        if (JS_IsException(exact)) return -1;
        BOOL fits = JS_StrictEq(ctx, exact, value);
        JS_FreeValue(ctx, exact);
        if (!fits) return storage_error(ctx, "BigInt exceeds signed 64-bit range");
        break;
    case JS_TAG_OBJECT:
        switch (JS_GetClassID(value)) {
        case JS_CLASS_DATE:
            if (JS_ThisDateValue(ctx, &ms, value)) return -1;
            if (!(ms >= -922337203685477.0 && ms <= 922325559211877.0))
                return storage_error(ctx, "date exceeds storage range");
            f->type = dybase_date_type;
            f->scalar.i64 = (int64_t)ms * 10000 + STORAGE_EPOCH;
            break;
        case JS_CLASS_ARRAY_BUFFER:
            f->type = dybase_bytes_type;
            f->bytes = JS_GetArrayBuffer(ctx, &n, value);
            if (!f->bytes && JS_HasException(ctx)) return -1;
            if (n > INT_MAX) return storage_error(ctx, "buffer too large");
            f->length = n;
            break;
        default:
            r = storage_record(ctx, db, value);
            if (!r) return -1;
            f->type = JS_GetClassID(value) == JS_CLASS_ARRAY ? dybase_array_ref_type :
                      JS_GetClassID(value) == JS_CLASS_STORAGE_INDEX ? dybase_index_ref_type :
                      dybase_object_ref_type;
            f->scalar.oid = r->oid;
        }
        break;
    default:
        return storage_error(ctx, "unsupported storage field type");
    }
    return 0;
}

/* Ordinary objects only. Inspect descriptors without invoking user getters. */
static int storage_element(JSContext *ctx, JSStorage *db, dybase_handle_t h,
                           JSObject *p, JSAtom atom, uint32_t i)
{
    JSProperty *pr;
    JSShapeProperty *sp = find_own_property(&pr, p, atom);
    int rc = 0;
    StorageField f = {0};
    JSValue value = JS_UNDEFINED;
    if (sp) {
        if ((sp->flags & JS_PROP_TMASK) == JS_PROP_AUTOINIT &&
            js_autoinit_get_id(pr) == JS_AUTOINIT_ID_STORAGE) {
            StorageRef *ref = pr->u.init->opaque;
            dybase_store_array_element(h, ref->kind, &ref->oid, 0);
            return storage_io(ctx);
        }
        if (sp->flags & JS_PROP_TMASK)
            return storage_error(ctx, "cannot persist an accessor property");
        value = pr->u.value;
    } else if (p->class_id == JS_CLASS_ARRAY && p->fast_array && i < p->u.array.count) {
        value = p->u.array.u.values[i];
    }
    rc = storage_scalar(ctx, db, value, &f);
    if (!rc) {
        dybase_store_array_element(h, f.type, storage_data(&f), f.length);
        rc = storage_io(ctx);
    }
    JS_FreeCString(ctx, f.string);
    return rc;
}

static JSValue storage_own_data(JSObject *p, JSAtom atom)
{
    JSProperty *pr;
    JSShapeProperty *sp = p ? find_own_property(&pr, p, atom) : NULL;
    if (sp && !(sp->flags & JS_PROP_TMASK)) return pr->u.value;
    if (sp && (sp->flags & JS_PROP_TMASK) == JS_PROP_VARREF)
        return *pr->u.var_ref->pvalue;
    return JS_UNDEFINED;
}

static int storage_write(JSContext *ctx, StorageRecord *r)
{
    JSObject *p = JS_VALUE_GET_OBJ(r->value);
    if (p->class_id == JS_CLASS_STORAGE_INDEX) return 0;
    BOOL array = p->class_id == JS_CLASS_ARRAY;
    JSPropertyEnum *names = NULL;
    uint32_t length = 0;
    JSValue ctor = storage_own_data(p->shape->proto, JS_ATOM_constructor);
    JSValue name = JS_IsObject(ctor) ? storage_own_data(JS_VALUE_GET_OBJ(ctor), JS_ATOM_name) : JS_UNDEFINED;
    const char *class_name = JS_IsString(name) ? JS_ToCString(ctx, name) : NULL;
    if (JS_IsString(name) && !class_name) return -1;
    dybase_handle_t h = dybase_begin_store_object(r->db->file, r->oid, class_name ? class_name : "");
    JS_FreeCString(ctx, class_name);
    if (!h) return storage_error(ctx, "cannot store record");
    int rc = -1;
    if (array) {
        if (JS_ToUint32(ctx, &length, p->prop[0].u.value)) goto done;
    } else if (JS_GetOwnPropertyNames(ctx, &names, &length, r->value,
                                     JS_GPN_STRING_MASK | JS_GPN_ENUM_ONLY)) goto done;
    if (length > INT_MAX) { storage_error(ctx, "record is too large"); goto done; }
    dybase_store_object_field(h, ".", array ? dybase_array_type : dybase_map_type, NULL, length);
    for (uint32_t i = 0; i < length; ++i) {
        JSAtom atom = array ? JS_NewAtomUInt32(ctx, i) : names[i].atom;
        if (!atom) goto done;
        if (!array) {
            size_t n;
            const char *key = JS_AtomToCStringLen(ctx, &n, atom);
            if (!key) goto done;
            if (n > INT_MAX) {
                JS_FreeCString(ctx, key);
                storage_error(ctx, "property key is too large");
                goto done;
            }
            dybase_store_array_element(h, dybase_chars_type, (void *)key, n);
            JS_FreeCString(ctx, key);
        }
        int error = storage_element(ctx, r->db, h, p, atom, i);
        if (array) JS_FreeAtom(ctx, atom);
        if (error) goto done;
    }
    rc = 0;
done:
    if (names) JS_FreePropertyEnum(ctx, names, length);
    if (rc) dybase_cancel_store_object(h);
    else { dybase_end_store_object(h); rc = storage_io(ctx); }
    return rc;
}


static JSValue storage_load_ref(JSContext *ctx, JSObject *p, JSAtom atom, void *opaque)
{
    StorageRef *ref = opaque;
    JSStorage *db = storage_handle(ctx, ref->owner, FALSE);
    return db ? storage_fetch(ctx, db, ref->oid, ref->kind) : JS_EXCEPTION;
}

static int storage_read_field(JSContext *ctx, JSStorage *db, dybase_handle_t h,
                              JSValue obj, JSAtom key)
{
    int type, n;
    void *ptr;
    JSValue value;
    if (!dybase_next_element_checked(h)) return storage_error(ctx, "incomplete record");
    dybase_get_value(h, &type, &ptr, &n);
    switch (type) {
    case dybase_object_ref_type: case dybase_array_ref_type: case dybase_index_ref_type: {
        if (find_own_property1(JS_VALUE_GET_OBJ(obj), key))
            return storage_error(ctx, "duplicate record key");
        StorageRef *ref = js_malloc(ctx, sizeof(*ref));
        if (!ref) return -1;
        ref->oid = *(dybase_oid_t *)ptr;
        ref->kind = type;
        ref->owner = JS_DupValue(ctx, db->owner);
        if (JS_DefineAutoInitProperty(ctx, obj, key, JS_AUTOINIT_ID_STORAGE, ref, JS_PROP_C_W_E) < 0) {
            JS_FreeValue(ctx, ref->owner);
            js_free(ctx, ref);
            return -1;
        }
        return 0;
    }
    case dybase_bool_type: value = JS_NewBool(ctx, *(uint8_t *)ptr); break;
    case dybase_int_type: value = JS_NewInt32(ctx, *(int32_t *)ptr); break;
    case dybase_long_type: value = JS_NewBigInt64(ctx, *(int64_t *)ptr); break;
    case dybase_real_type: value = JS_NewFloat64(ctx, *(double *)ptr); break;
    case dybase_date_type:
        value = JS_NewDate(ctx, (double)(*(int64_t *)ptr / 10000 - STORAGE_EPOCH / 10000));
        break;
    case dybase_chars_type: value = n ? JS_NewStringLen(ctx, ptr, n) : JS_NULL; break;
    case dybase_bytes_type: value = JS_NewArrayBufferCopy(ctx, ptr, n); break;
    case dybase_array_type: if (n) goto invalid; value = JS_NewString(ctx, ""); break;
    case dybase_map_type: if (n) goto invalid; value = JS_UNDEFINED; break;
    default:
    invalid:
        return storage_error(ctx, "invalid record field type");
    }
    if (JS_IsException(value)) return -1;
    return JS_DefinePropertyValue(ctx, obj, key, value, JS_PROP_C_W_E) < 0 ? -1 : 0;
}

static JSValue storage_fetch(JSContext *ctx, JSStorage *db, dybase_oid_t oid, int kind)
{
    for (StorageRecord *r = db->buckets[oid % countof(db->buckets)]; r; r = r->bucket_next)
        if (r->oid == oid) return JS_DupValue(ctx, r->value);
    JSValue obj = JS_UNDEFINED;
    dybase_handle_t h = NULL;
    if (kind == dybase_index_ref_type) {
        obj = JS_NewObjectClass(ctx, JS_CLASS_STORAGE_INDEX);
    } else {
        h = dybase_begin_load_object(db->file, oid);
        if (!h) return JS_ThrowInternalError(ctx, "cannot load record");
        const char *name = dybase_get_class_name(h);
        const char *field = dybase_next_field(h);
        if (!field) h = NULL; /* the original C API releases an exhausted handle */
        if (!field || strcmp(field, ".") != 0) goto invalid;
        int type, n;
        void *ptr;
        dybase_get_value(h, &type, &ptr, &n);
        BOOL array = type == dybase_array_type;
        if (n < 0 || (!array && type != dybase_map_type)) goto invalid;
        obj = array ? JS_NewArray(ctx) : JS_NewObject(ctx);
        if (JS_IsException(obj)) goto fail;
        if (array) {
            if (convert_fast_array_to_array(ctx, JS_VALUE_GET_OBJ(obj)) < 0 ||
                JS_SetProperty(ctx, obj, JS_ATOM_length, JS_NewUint32(ctx, n)) < 0) goto fail;
        } else if (*name && strcmp(name, "Object") != 0) {
            JSAtom atom = JS_NewAtom(ctx, name);
            if (!atom) goto fail;
            JSValue ctor = storage_own_data(JS_VALUE_GET_OBJ(ctx->global_var_obj), atom);
            if (!JS_IsObject(ctor)) ctor = storage_own_data(JS_VALUE_GET_OBJ(ctx->global_obj), atom);
            JS_FreeAtom(ctx, atom);
            if (JS_IsObject(ctor)) {
                JSValue proto = storage_own_data(JS_VALUE_GET_OBJ(ctor), JS_ATOM_prototype);
                if (JS_IsObject(proto) && JS_SetPrototype(ctx, obj, proto) < 0) goto fail;
            }
        }
        for (int i = 0; i < n; i++) {
            JSAtom atom;
            if (array) atom = JS_NewAtomUInt32(ctx, i);
            else {
                if (!dybase_next_element_checked(h)) goto invalid;
                int key_type, length;
                void *key;
                dybase_get_value(h, &key_type, &key, &length);
                if (key_type != dybase_chars_type) goto invalid;
                atom = JS_NewAtomLen(ctx, key, length);
            }
            if (!atom) goto fail;
            int rc = storage_read_field(ctx, db, h, obj, atom);
            JS_FreeAtom(ctx, atom);
            if (rc < 0) goto fail;
        }
    }
    if (JS_IsException(obj) || !storage_attach(ctx, db, obj, oid)) goto fail;
    if (h) dybase_end_load_object(h);
    return obj;
invalid:
    storage_error(ctx, "invalid DyBase record");
fail:
    if (h) dybase_end_load_object(h);
    JS_FreeValue(ctx, obj);
    return JS_EXCEPTION;
}

static int storage_commit(JSContext *ctx, JSStorage *db)
{
    if (!db->writable) return 0;
    /* Writing one record may attach more records at the tail. */
    for (StorageRecord *r = db->records; r; r = r->next)
        if (storage_write(ctx, r)) return -1;
    dybase_set_root_object(db->file, db->root);
    dybase_commit(db->file);
    return storage_io(ctx);
}

static void storage_release(JSRuntime *rt, JSStorage *db)
{
    if (!db->file) return;
    for (StorageRecord *r = db->records; r; r = r->next)
        JS_VALUE_GET_OBJ(r->value)->storage_record = NULL;
    while (db->records) {
        StorageRecord *r = db->records;
        db->records = r->next;
        JS_FreeValueRT(rt, r->value);
        js_free_rt(rt, r);
    }
    dybase_close(db->file);
    db->file = NULL;
}

static void storage_finalizer(JSRuntime *rt, JSValue val)
{
    JSStorage *db = JS_GetOpaque(val, JS_CLASS_STORAGE_HANDLE);
    if (db) { storage_release(rt, db); js_free_rt(rt, db); }
}

static void storage_mark(JSRuntime *rt, JSValueConst val, JS_MarkFunc *mark)
{
    JSStorage *db = JS_GetOpaque(val, JS_CLASS_STORAGE_HANDLE);
    if (db)
        for (StorageRecord *r = db->records; r; r = r->next) JS_MarkValue(rt, r->value, mark);
}

static void storage_mark_context(JSRuntime *rt, JSContext *ctx, JS_MarkFunc *mark)
{
    for (JSStorage *db = ctx->storage_list; db; db = db->next) JS_MarkValue(rt, db->owner, mark);
}

static void storage_unlink(JSContext *ctx, JSStorage *db)
{
    JSStorage **link = &db->context->storage_list;
    while (*link != db) link = &(*link)->next;
    *link = db->next;
    storage_release(ctx->rt, db);
    JS_FreeValue(ctx, db->owner);
}

static void storage_discard_context(JSContext *ctx)
{
    while (ctx->storage_list) {
        JSStorage *db = ctx->storage_list;
        if (db->writable) dybase_rollback(db->file);
        storage_unlink(ctx, db);
    }
}

static int storage_detach(JSContext *ctx, JSStorage *db)
{
    /* Materialize remaining links while the database is available, so an
       object held by script remains a normal JS object after explicit close. */
    for (StorageRecord *r = db->records; r; r = r->next) {
        JSObject *p = JS_VALUE_GET_OBJ(r->value);
        for (uint32_t i = 0; i < p->shape->prop_count; ++i) {
            JSShapeProperty *sp = &get_shape_prop(p->shape)[i];
            JSProperty *pr = &p->prop[i];
            if (sp->atom && (sp->flags & JS_PROP_TMASK) == JS_PROP_AUTOINIT &&
                js_autoinit_get_id(pr) == JS_AUTOINIT_ID_STORAGE &&
                JS_AutoInitProperty(ctx, p, sp->atom, pr, sp) < 0) return -1;
        }
    }
    return 0;
}

/* Replace persisted object links with lazy slots, then drop cache-only records.
   External JS references continue to resolve to the same object by OID. */
static int storage_trim(JSContext *ctx, JSStorage *db)
{
    for (StorageRecord *r = db->records; r; r = r->next) {
        JSObject *p = JS_VALUE_GET_OBJ(r->value);
        if (p->class_id == JS_CLASS_ARRAY && p->fast_array) {
            for (uint32_t j = 0; j < p->u.array.count; j++) {
                JSValue v = p->u.array.u.values[j];
                if (JS_IsObject(v) && JS_VALUE_GET_OBJ(v)->storage_record) {
                    if (convert_fast_array_to_array(ctx, p)) return -1;
                    break;
                }
            }
        }
        for (uint32_t i = 0; i < p->shape->prop_count; i++) {
            JSShapeProperty *sp = &get_shape_prop(p->shape)[i];
            if (!sp->atom || (sp->flags & JS_PROP_TMASK) ||
                !(sp->flags & JS_PROP_ENUMERABLE)) continue;
            JSValue old = p->prop[i].u.value;
            StorageRecord *target = JS_IsObject(old) ? JS_VALUE_GET_OBJ(old)->storage_record : NULL;
            if (!target || target->db != db) continue;
            if (js_shape_prepare_update(ctx, p, &sp)) return -1;
            StorageRef *ref = js_malloc(ctx, sizeof(*ref));
            if (!ref) return -1;
            JSPropertyAutoInit *init = js_malloc(ctx, sizeof(*init));
            if (!init) { js_free(ctx, ref); return -1; }
            ref->owner = JS_DupValue(ctx, db->owner);
            ref->oid = target->oid;
            JSClassID id = JS_GetClassID(old);
            ref->kind = id == JS_CLASS_ARRAY ? dybase_array_ref_type :
                        id == JS_CLASS_STORAGE_INDEX ? dybase_index_ref_type : dybase_object_ref_type;
            init->realm_and_id = (uintptr_t)JS_DupContext(ctx) | JS_AUTOINIT_ID_STORAGE;
            init->opaque = ref;
            p->prop[i].u.init = init;
            sp->flags |= JS_PROP_AUTOINIT;
            JS_FreeValue(ctx, old);
        }
    }
    StorageRecord **link = &db->records;
    while (*link) {
        StorageRecord *r = *link;
        JSObject *p = JS_VALUE_GET_OBJ(r->value);
        if (js_rc(p)->ref_count != 1 || p->weakref_count) { link = &r->next; continue; }
        StorageRecord **bucket = &db->buckets[r->oid % countof(db->buckets)];
        while (*bucket != r) bucket = &(*bucket)->bucket_next;
        *bucket = r->bucket_next;
        *link = r->next;
        p->storage_record = NULL;
        JS_FreeValue(ctx, r->value);
        js_free(ctx, r);
    }
    db->tail = link;
    return 0;
}

int JS_StorageCheckpoint(JSContext *ctx, int close)
{
    if (!close && !ctx->storage_gc_pending) return 0;
    ctx->storage_gc_pending = FALSE;
    JSValue first_error = JS_UNDEFINED;
    for (JSStorage *db = ctx->storage_list, *next; db; db = next) {
        next = db->next;
        if (storage_commit(ctx, db) < 0) {
            if (!close) return -1;
            JSValue error = JS_GetException(ctx);
            if (JS_IsUndefined(first_error)) first_error = error;
            else JS_FreeValue(ctx, error);
            if (db->writable) dybase_rollback(db->file);
        }
        if (close) storage_unlink(ctx, db);
        else if (db->writable && storage_trim(ctx, db)) return -1;
    }
    if (!JS_IsUndefined(first_error)) { JS_Throw(ctx, first_error); return -1; }
    return 0;
}

static void storage_silent_error(int code, const char *msg) { /* retrieved by storage_io */ }

static JSValue storage_open(JSContext *ctx, JSValueConst self, int argc, JSValueConst *argv)
{
    if (argc < 1 || !JS_IsString(argv[0])) return JS_ThrowTypeError(ctx, "expected a database path");
    size_t n;
    const char *path = JS_ToCStringLen(ctx, &n, argv[0]);
    if (!path) return JS_EXCEPTION;
    BOOL writable = argc < 2 || JS_IsUndefined(argv[1]) || JS_ToBool(ctx, argv[1]);
    dybase_storage_t file = NULL;
    if (n && strlen(path) == n) file = dybase_open(path, 0, storage_silent_error, writable);
    JS_FreeCString(ctx, path);
    dybase_take_error();
    if (!file) return JS_NULL;
    JSValue obj = JS_NewObjectClass(ctx, JS_CLASS_STORAGE_HANDLE);
    JSStorage *db = JS_IsException(obj) ? NULL : js_mallocz(ctx, sizeof(*db));
    if (!db) { dybase_close(file); JS_FreeValue(ctx, obj); return JS_EXCEPTION; }
    db->context = ctx;
    db->file = file;
    db->writable = writable;
    db->root = dybase_get_root_object(file);
    if (writable && db->root) {
        dybase_gc(file);
        if (storage_io(ctx)) {
            dybase_close(file); js_free(ctx, db); JS_FreeValue(ctx, obj); return JS_EXCEPTION;
        }
    }
    db->tail = &db->records;
    db->owner = JS_DupValue(ctx, obj);
    db->next = ctx->storage_list;
    ctx->storage_list = db;
    JS_SetOpaque(obj, db);
    return obj;
}

static JSValue storage_get_root(JSContext *ctx, JSValueConst self)
{
    JSStorage *db = storage_handle(ctx, self, FALSE);
    if (!db) return JS_EXCEPTION;
    return db->root ? storage_fetch(ctx, db, db->root, dybase_object_ref_type) : JS_NULL;
}

static JSValue storage_set_root(JSContext *ctx, JSValueConst self, JSValueConst value)
{
    JSStorage *db = storage_handle(ctx, self, TRUE);
    if (!db) return JS_EXCEPTION;
    if (JS_IsNull(value)) db->root = 0;
    else {
        if (JS_GetClassID(value) == JS_CLASS_STORAGE_INDEX)
            return JS_ThrowTypeError(ctx, "root must be an object or array");
        StorageRecord *r = storage_record(ctx, db, value);
        if (!r) return JS_EXCEPTION;
        db->root = r->oid;
    }
    return JS_UNDEFINED;
}

static JSValue storage_flush(JSContext *ctx, JSValueConst self, int argc, JSValueConst *argv)
{
    JSStorage *db = storage_handle(ctx, self, FALSE);
    return db && !storage_commit(ctx, db) ? JS_UNDEFINED : JS_EXCEPTION;
}

static JSValue storage_close(JSContext *ctx, JSValueConst self, int argc, JSValueConst *argv)
{
    JSStorage *db = JS_GetOpaque2(ctx, self, JS_CLASS_STORAGE_HANDLE);
    if (!db) return JS_EXCEPTION;
    if (!db->file) return JS_UNDEFINED;
    if (storage_commit(ctx, db) || storage_detach(ctx, db)) return JS_EXCEPTION;
    storage_unlink(ctx, db);
    return JS_TRUE;
}


static const struct { const char *name; int type; } storage_keys[] = {
    {"integer", dybase_int_type}, {"long", dybase_long_type}, {"float", dybase_real_type},
    {"date", dybase_date_type}, {"string", dybase_chars_type}
};

static JSValue storage_create_index(JSContext *ctx, JSValueConst self, int argc, JSValueConst *argv)
{
    JSStorage *db = storage_handle(ctx, self, TRUE);
    if (!db) return JS_EXCEPTION;
    if (!argc || !JS_IsString(argv[0])) return JS_ThrowTypeError(ctx, "expected index type");
    const char *name = JS_ToCString(ctx, argv[0]);
    if (!name) return JS_EXCEPTION;
    int type = -1;
    for (size_t i = 0; i < countof(storage_keys); ++i)
        if (!strcmp(name, storage_keys[i].name)) type = storage_keys[i].type;
    JS_FreeCString(ctx, name);
    if (type < 0) return JS_ThrowTypeError(ctx, "unknown index type");
    BOOL unique = argc < 2 || JS_IsUndefined(argv[1]) || JS_ToBool(ctx, argv[1]);
    dybase_oid_t id = dybase_create_index(db->file, type, unique);
    if (!id || storage_io(ctx)) return JS_ThrowInternalError(ctx, "cannot create index");
    return storage_fetch(ctx, db, id, dybase_index_ref_type);
}

static StorageRecord *storage_index(JSContext *ctx, JSValueConst self, BOOL write)
{
    StorageRecord *r = JS_GetClassID(self) == JS_CLASS_STORAGE_INDEX ?
        JS_VALUE_GET_OBJ(self)->storage_record : NULL;
    if (!r) storage_error(ctx, "invalid or closed storage index");
    else if (write && !r->db->writable) storage_error(ctx, "read-only storage");
    else return r;
    return NULL;
}

static int storage_key(JSContext *ctx, StorageRecord *r, int type, JSValueConst key, StorageField *f)
{
    if (type == dybase_chars_type && JS_IsString(key)) return storage_string(ctx, f, key);
    if (type == dybase_real_type && JS_IsNumber(key)) {
        f->type = type;
        if (JS_ToFloat64(ctx, &f->scalar.number, key)) return -1;
        if (isnan(f->scalar.number)) return storage_error(ctx, "invalid numeric key");
        return 0;
    }
    if ((type == dybase_date_type && JS_GetClassID(key) == JS_CLASS_DATE) ||
        (type == dybase_long_type && JS_IsBigInt(ctx, key)) ||
        (type == dybase_int_type && JS_VALUE_GET_TAG(key) == JS_TAG_INT))
        return storage_scalar(ctx, r->db, key, f);
    return storage_error(ctx, "key does not match index type");
}

static JSValue storage_index_edit(JSContext *ctx, JSValueConst self, int argc,
                                  JSValueConst *argv, int remove)
{
    StorageRecord *r = storage_index(ctx, self, TRUE);
    if (!r) return JS_EXCEPTION;
    if (argc < (remove ? 1 : 2)) return JS_ThrowTypeError(ctx, "missing index argument");
    dybase_storage_t file = r->db->file;
    int type = dybase_get_index_type(file, r->oid);
    StorageField key = {0};
    JSValue result = JS_EXCEPTION;
    if (storage_key(ctx, r, type, argv[0], &key)) goto done;
    dybase_oid_t oid = 0;
    if (argc > 1 && !JS_IsUndefined(argv[1])) {
        if (JS_GetClassID(argv[1]) != JS_CLASS_OBJECT) {
            storage_error(ctx, "index values must be objects");
            goto done;
        }
        StorageRecord *value = JS_VALUE_GET_OBJ(argv[1])->storage_record;
        if (remove && (!value || value->db != r->db)) { result = JS_FALSE; goto done; }
        if (!remove) value = storage_record(ctx, r->db, argv[1]);
        if (!value) goto done;
        oid = value->oid;
    } else if (!remove || !dybase_is_index_unique(file, r->oid)) {
        storage_error(ctx, "index value required");
        goto done;
    }
    int ok = remove ? dybase_remove_from_index(file, r->oid, storage_data(&key), type, key.length, oid) :
                      dybase_insert_in_index(file, r->oid, storage_data(&key), type, key.length, oid,
                                             argc > 2 && JS_ToBool(ctx, argv[2]));
    if (!storage_io(ctx)) result = JS_NewBool(ctx, ok);
done:
    JS_FreeCString(ctx, key.string);
    return result;
}

typedef struct {
    JSValue owner;
    dybase_oid_t *ids;
    int n, pos;
    BOOL ascending;
} StorageIter;

static void storage_iter_free(JSRuntime *rt, JSValue val)
{
    StorageIter *it = JS_GetOpaque(val, JS_CLASS_STORAGE_ITER);
    if (it) {
        dybase_free_selection(NULL, it->ids, it->n);
        JS_FreeValueRT(rt, it->owner);
        js_free_rt(rt, it);
    }
}

static void storage_iter_mark(JSRuntime *rt, JSValueConst val, JS_MarkFunc *mark)
{
    StorageIter *it = JS_GetOpaque(val, JS_CLASS_STORAGE_ITER);
    if (it) JS_MarkValue(rt, it->owner, mark);
}

static JSValue storage_next(JSContext *ctx, JSValueConst self, int argc,
                            JSValueConst *argv, int *done, int magic)
{
    StorageIter *it = JS_GetOpaque2(ctx, self, JS_CLASS_STORAGE_ITER);
    if (!it) return JS_EXCEPTION;
    JSStorage *db = storage_handle(ctx, it->owner, FALSE);
    if (!db) return JS_EXCEPTION;
    *done = it->pos >= it->n;
    if (*done) return JS_UNDEFINED;
    int i = it->ascending ? it->pos : it->n - 1 - it->pos;
    JSValue value = storage_fetch(ctx, db, it->ids[i], dybase_object_ref_type);
    if (!JS_IsException(value)) it->pos++;
    return value;
}

enum { STORAGE_GET, STORAGE_SELECT, STORAGE_LENGTH };

static JSValue storage_search(JSContext *ctx, JSValueConst self, int argc,
                              JSValueConst *argv, int mode)
{
    StorageRecord *r = storage_index(ctx, self, FALSE);
    if (!r) return JS_EXCEPTION;
    if (mode == STORAGE_GET && !argc) return JS_ThrowTypeError(ctx, "index key required");
    dybase_storage_t file = r->db->file;
    int type = dybase_get_index_type(file, r->oid);
    StorageField lo = {0}, hi = {0};
    void *low = NULL, *high = NULL;
    JSValue result = JS_EXCEPTION;
    dybase_oid_t *ids = NULL;
    int n = 0;
    if (argc && (mode == STORAGE_GET || !(JS_IsNull(argv[0]) || JS_IsUndefined(argv[0])))) {
        if (storage_key(ctx, r, type, argv[0], &lo)) goto done;
        low = storage_data(&lo);
    }
    if (mode == STORAGE_GET) high = low;
    else if (argc > 1 && !JS_IsNull(argv[1]) && !JS_IsUndefined(argv[1])) {
        if (storage_key(ctx, r, type, argv[1], &hi)) goto done;
        high = storage_data(&hi);
    }
    n = dybase_index_search(file, r->oid, type, low, lo.length,
        argc < 4 || JS_IsUndefined(argv[3]) || JS_ToBool(ctx, argv[3]),
        high, mode == STORAGE_GET ? lo.length : hi.length,
        argc < 5 || JS_IsUndefined(argv[4]) || JS_ToBool(ctx, argv[4]), &ids);
    if (storage_io(ctx)) goto done;
    if (mode == STORAGE_LENGTH) result = JS_NewInt32(ctx, n);
    else if (mode == STORAGE_SELECT) {
        result = JS_NewObjectClass(ctx, JS_CLASS_STORAGE_ITER);
        if (JS_IsException(result)) goto done;
        StorageIter *it = js_mallocz(ctx, sizeof(*it));
        if (!it) goto fail;
        it->owner = JS_DupValue(ctx, r->db->owner);
        it->ids = ids; ids = NULL;
        it->n = n;
        it->ascending = argc < 3 || JS_IsUndefined(argv[2]) || JS_ToBool(ctx, argv[2]);
        JS_SetOpaque(result, it);
    } else if (dybase_is_index_unique(file, r->oid)) {
        result = n ? storage_fetch(ctx, r->db, ids[0], dybase_object_ref_type) : JS_NULL;
    } else {
        result = JS_NewArray(ctx);
        if (JS_IsException(result)) goto done;
        for (int i = 0; i < n; ++i) {
            JSValue obj = storage_fetch(ctx, r->db, ids[i], dybase_object_ref_type);
            if (JS_IsException(obj) || JS_DefinePropertyValueUint32(ctx, result, i, obj, JS_PROP_C_W_E) < 0)
                goto fail;
        }
    }
    goto done;
fail:
    JS_FreeValue(ctx, result);
    result = JS_EXCEPTION;
done:
    if (ids) dybase_free_selection(file, ids, n);
    JS_FreeCString(ctx, lo.string);
    JS_FreeCString(ctx, hi.string);
    return result;
}

static JSValue storage_index_length(JSContext *ctx, JSValueConst self)
{
    return storage_search(ctx, self, 0, NULL, STORAGE_LENGTH);
}

static JSValue storage_index_unique(JSContext *ctx, JSValueConst self)
{
    StorageRecord *r = storage_index(ctx, self, FALSE);
    return r ? JS_NewBool(ctx, dybase_is_index_unique(r->db->file, r->oid)) : JS_EXCEPTION;
}

static JSValue storage_index_type(JSContext *ctx, JSValueConst self)
{
    StorageRecord *r = storage_index(ctx, self, FALSE);
    if (!r) return JS_EXCEPTION;
    int type = dybase_get_index_type(r->db->file, r->oid);
    for (size_t i = 0; i < countof(storage_keys); ++i)
        if (type == storage_keys[i].type) return JS_NewString(ctx, storage_keys[i].name);
    return JS_ThrowInternalError(ctx, "unknown index key type");
}

static JSValue storage_index_clear(JSContext *ctx, JSValueConst self, int argc, JSValueConst *argv)
{
    StorageRecord *r = storage_index(ctx, self, TRUE);
    if (!r) return JS_EXCEPTION;
    dybase_clear_index(r->db->file, r->oid);
    return storage_io(ctx) ? JS_EXCEPTION : JS_UNDEFINED;
}

static const JSCFunctionListEntry storage_methods[] = {
    JS_CFUNC_DEF("commit", 0, storage_flush),
    JS_CFUNC_DEF("close", 0, storage_close),
    JS_CFUNC_DEF("createIndex", 1, storage_create_index),
    JS_CGETSET_DEF("root", storage_get_root, storage_set_root),
};
static const JSCFunctionListEntry storage_index_methods[] = {
    JS_CFUNC_MAGIC_DEF("set", 2, storage_index_edit, 0),
    JS_CFUNC_MAGIC_DEF("delete", 1, storage_index_edit, 1),
    JS_CFUNC_MAGIC_DEF("get", 1, storage_search, STORAGE_GET),
    JS_CFUNC_MAGIC_DEF("select", 2, storage_search, STORAGE_SELECT),
    JS_CFUNC_MAGIC_DEF("[Symbol.iterator]", 0, storage_search, STORAGE_SELECT),
    JS_CFUNC_DEF("clear", 0, storage_index_clear),
    JS_CGETSET_DEF("length", storage_index_length, NULL),
    JS_CGETSET_DEF("type", storage_index_type, NULL),
    JS_CGETSET_DEF("unique", storage_index_unique, NULL),
};
static const JSCFunctionListEntry storage_iter_methods[] = {
    JS_ITERATOR_NEXT_DEF("next", 0, storage_next, 0),
};
static const JSCFunctionListEntry storage_exports[] = { JS_CFUNC_DEF("open", 2, storage_open) };

static int storage_module_init(JSContext *ctx, JSModuleDef *m)
{
    static const JSClassDef classes[] = {
        { "Storage", .finalizer = storage_finalizer, .gc_mark = storage_mark },
        { "StorageIndex" },
        { "StorageIterator", .finalizer = storage_iter_free, .gc_mark = storage_iter_mark },
    };
    for (size_t i = 0; i < countof(classes); ++i) {
        JSClassID id = JS_CLASS_STORAGE_HANDLE + i;
        if (!JS_IsRegisteredClass(ctx->rt, id) && JS_NewClass(ctx->rt, id, &classes[i]) < 0)
            return -1;
        JSValue proto = id == JS_CLASS_STORAGE_ITER ?
            JS_NewObjectProto(ctx, ctx->class_proto[JS_CLASS_ITERATOR]) : JS_NewObject(ctx);
        if (JS_IsException(proto)) return -1;
        const JSCFunctionListEntry *methods = i == 0 ? storage_methods : i == 1 ? storage_index_methods : storage_iter_methods;
        int length = i == 0 ? countof(storage_methods) : i == 1 ? countof(storage_index_methods) : countof(storage_iter_methods);
        int rc = JS_SetPropertyFunctionList(ctx, proto, methods, length);
        JS_SetClassProto(ctx, id, proto);
        if (rc < 0) return -1;
    }
    return JS_SetModuleExportList(ctx, m, storage_exports, countof(storage_exports));
}

JSModuleDef *js_init_module_storage(JSContext *ctx, const char *name)
{
    JSModuleDef *m = JS_NewCModule(ctx, name, storage_module_init);
    if (!m || JS_AddModuleExportList(ctx, m, storage_exports, countof(storage_exports)) < 0) return NULL;
    return m;
}

int JS_InstallStorage(JSContext *ctx)
{
#ifdef QUICKJS_PASCAL
    if (!storage_backend.open) return storage_error(ctx, "DyBase backend not loaded");
#endif
    if (!ctx->storage_installed) {
        if (!js_init_module_storage(ctx, "storage")) return -1;
        ctx->storage_installed = TRUE;
    }
    return 0;
}
