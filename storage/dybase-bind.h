/* The Delphi host binds the backend once under its process-wide loader lock. */
#ifdef QUICKJS_PASCAL
typedef void *(*StorageLookup)(void *module, const char *symbol);
typedef struct {
    __typeof__(&dybase_storage_abi) storage_abi;
    __typeof__(&dybase_take_error) take_error;
    __typeof__(&dybase_next_element_checked) next_element_checked;
    __typeof__(&dybase_open) open;
    __typeof__(&dybase_close) close;
    __typeof__(&dybase_commit) commit;
    __typeof__(&dybase_rollback) rollback;
    __typeof__(&dybase_get_root_object) get_root_object;
    __typeof__(&dybase_set_root_object) set_root_object;
    __typeof__(&dybase_allocate_object) allocate_object;
    __typeof__(&dybase_begin_load_object) begin_load_object;
    __typeof__(&dybase_end_load_object) end_load_object;
    __typeof__(&dybase_get_class_name) get_class_name;
    __typeof__(&dybase_next_field) next_field;
    __typeof__(&dybase_get_value) get_value;
    __typeof__(&dybase_begin_store_object) begin_store_object;
    __typeof__(&dybase_cancel_store_object) cancel_store_object;
    __typeof__(&dybase_end_store_object) end_store_object;
    __typeof__(&dybase_store_object_field) store_object_field;
    __typeof__(&dybase_store_array_element) store_array_element;
    __typeof__(&dybase_create_index) create_index;
    __typeof__(&dybase_is_index_unique) is_index_unique;
    __typeof__(&dybase_get_index_type) get_index_type;
    __typeof__(&dybase_insert_in_index) insert_in_index;
    __typeof__(&dybase_remove_from_index) remove_from_index;
    __typeof__(&dybase_clear_index) clear_index;
    __typeof__(&dybase_index_search) index_search;
    __typeof__(&dybase_free_selection) free_selection;
    __typeof__(&dybase_gc) gc;
} StorageBackend;
static StorageBackend storage_backend;

int JS_BindStorageBackend(void *module, StorageLookup lookup)
{
    StorageBackend next;
    if (storage_backend.open) return 0;
    if (!(next.storage_abi = lookup(module, "dybase_storage_abi"))) return -1;
    if (!(next.take_error = lookup(module, "dybase_take_error"))) return -1;
    if (!(next.next_element_checked = lookup(module, "dybase_next_element_checked"))) return -1;
    if (!(next.open = lookup(module, "dybase_open"))) return -1;
    if (!(next.close = lookup(module, "dybase_close"))) return -1;
    if (!(next.commit = lookup(module, "dybase_commit"))) return -1;
    if (!(next.rollback = lookup(module, "dybase_rollback"))) return -1;
    if (!(next.get_root_object = lookup(module, "dybase_get_root_object"))) return -1;
    if (!(next.set_root_object = lookup(module, "dybase_set_root_object"))) return -1;
    if (!(next.allocate_object = lookup(module, "dybase_allocate_object"))) return -1;
    if (!(next.begin_load_object = lookup(module, "dybase_begin_load_object"))) return -1;
    if (!(next.end_load_object = lookup(module, "dybase_end_load_object"))) return -1;
    if (!(next.get_class_name = lookup(module, "dybase_get_class_name"))) return -1;
    if (!(next.next_field = lookup(module, "dybase_next_field"))) return -1;
    if (!(next.get_value = lookup(module, "dybase_get_value"))) return -1;
    if (!(next.begin_store_object = lookup(module, "dybase_begin_store_object"))) return -1;
    if (!(next.cancel_store_object = lookup(module, "dybase_cancel_store_object"))) return -1;
    if (!(next.end_store_object = lookup(module, "dybase_end_store_object"))) return -1;
    if (!(next.store_object_field = lookup(module, "dybase_store_object_field"))) return -1;
    if (!(next.store_array_element = lookup(module, "dybase_store_array_element"))) return -1;
    if (!(next.create_index = lookup(module, "dybase_create_index"))) return -1;
    if (!(next.is_index_unique = lookup(module, "dybase_is_index_unique"))) return -1;
    if (!(next.get_index_type = lookup(module, "dybase_get_index_type"))) return -1;
    if (!(next.insert_in_index = lookup(module, "dybase_insert_in_index"))) return -1;
    if (!(next.remove_from_index = lookup(module, "dybase_remove_from_index"))) return -1;
    if (!(next.clear_index = lookup(module, "dybase_clear_index"))) return -1;
    if (!(next.index_search = lookup(module, "dybase_index_search"))) return -1;
    if (!(next.free_selection = lookup(module, "dybase_free_selection"))) return -1;
    if (!(next.gc = lookup(module, "dybase_gc"))) return -1;
    if (next.storage_abi() != 1) return -1;
    storage_backend = next;
    return 0;
}
#define dybase_storage_abi storage_backend.storage_abi
#define dybase_take_error storage_backend.take_error
#define dybase_next_element_checked storage_backend.next_element_checked
#define dybase_open storage_backend.open
#define dybase_close storage_backend.close
#define dybase_commit storage_backend.commit
#define dybase_rollback storage_backend.rollback
#define dybase_get_root_object storage_backend.get_root_object
#define dybase_set_root_object storage_backend.set_root_object
#define dybase_allocate_object storage_backend.allocate_object
#define dybase_begin_load_object storage_backend.begin_load_object
#define dybase_end_load_object storage_backend.end_load_object
#define dybase_get_class_name storage_backend.get_class_name
#define dybase_next_field storage_backend.next_field
#define dybase_get_value storage_backend.get_value
#define dybase_begin_store_object storage_backend.begin_store_object
#define dybase_cancel_store_object storage_backend.cancel_store_object
#define dybase_end_store_object storage_backend.end_store_object
#define dybase_store_object_field storage_backend.store_object_field
#define dybase_store_array_element storage_backend.store_array_element
#define dybase_create_index storage_backend.create_index
#define dybase_is_index_unique storage_backend.is_index_unique
#define dybase_get_index_type storage_backend.get_index_type
#define dybase_insert_in_index storage_backend.insert_in_index
#define dybase_remove_from_index storage_backend.remove_from_index
#define dybase_clear_index storage_backend.clear_index
#define dybase_index_search storage_backend.index_search
#define dybase_free_selection storage_backend.free_selection
#define dybase_gc storage_backend.gc
#endif
