/* Regression checks for the embedding API. */
#include <assert.h>
#include <string.h>
#include "quickjs.h"

static void test_legacy_bytecode(JSContext *ctx)
{
    /* qjsc -s -c from cda9399f, compiling "42;". */
    static const uint8_t bytecode[] = {
        0x05, 0x00, 0x0c, 0x00, 0x02, 0x00, 0xae, 0x01,
        0x00, 0x01, 0x00, 0x01, 0x00, 0x00, 0x00, 0x04,
        0x01, 0x00, 0x00, 0x00, 0x00, 0xc1, 0x2a, 0xd1,
        0x28,
    };
    JSValue result, error;
    const char *message;

    result = JS_ReadObject(ctx, bytecode, sizeof(bytecode), JS_READ_OBJ_BYTECODE);
    assert(JS_IsException(result));
    error = JS_GetException(ctx);
    message = JS_ToCString(ctx, error);
    assert(message && strstr(message, "invalid version"));
    JS_FreeCString(ctx, message);
    JS_FreeValue(ctx, error);
}

int main(void)
{
    JSRuntime *rt = JS_NewRuntime();
    JSContext *ctx = JS_NewContext(rt);
    JSValue arg = JS_NewInt32(ctx, 7);
    JSValue arr = JS_NewFastArray(ctx, 1, &arg), *items;
    uint32_t count;
    int64_t length;
    size_t size, remaining;
    uint8_t *data;
    JSValue value, error, stack;
    const char *str;
    const char code[] = "throw Error('line')";

    test_legacy_bytecode(ctx);
    assert(JS_GetFastArray(ctx, arr, &items, &count) && count == 1);
    assert(JS_VALUE_GET_INT(items[0]) == 7);
    assert(JS_GetPropertyLength(ctx, &length, arr) == 0 && length == 1);
    JS_FreeValue(ctx, arr);
    data = JS_WriteObject(ctx, &size, arg, 0);
    assert(data);
    data = js_realloc(ctx, data, size + 1);
    assert(data);
    data[size] = 0;
    value = JS_ReadObject2(ctx, data, size + 1, 0, &remaining);
    assert(JS_VALUE_GET_INT(value) == 7 && remaining == 1);
    js_free(ctx, data);
    JS_FreeValue(ctx, value);
    value = JS_Eval2(ctx, code, sizeof(code) - 1, "origin.js", JS_EVAL_TYPE_GLOBAL, 42);
    assert(JS_IsException(value));
    error = JS_GetException(ctx);
    stack = JS_GetPropertyStr(ctx, error, "stack");
    str = JS_ToCString(ctx, stack);
    assert(str && strstr(str, "origin.js:42"));
    JS_FreeCString(ctx, str);
    JS_FreeValue(ctx, stack);
    JS_FreeValue(ctx, error);
    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
    return 0;
}
