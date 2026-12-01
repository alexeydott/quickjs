/* JSX syntax from the c-smile/quickjspp fork, adapted to the current parser.
   Calls the global JSX(tag, attributes, children) factory. */
static __exception int next_web_token(JSParseState *s) {
  s->allow_web_name_token = 1;
  int r = next_token(s);
  s->allow_web_name_token = 0;
  return r;
}

static BOOL has_jsx_text(const uint8_t *start, const uint8_t *end)
{
  for (; start < end; start++) {
    if (!lre_is_space(*start))
      return TRUE;
  }
  return FALSE;
}

static int js_parse_jsx_expr(JSParseState *s)
{
  if (js_check_stack_overflow(s->ctx->rt, 0))
    return js_parse_error(s, "JSX nesting is too deep");
  int kids_count = 0;
  JSAtom  tag_atom = JS_ATOM_NULL;
  JSValue tag = JS_UNINITIALIZED;
  JSAtom  attr_name = JS_ATOM_NULL;
  JSValue attr_value = JS_UNINITIALIZED;

  const char* errmsg = "invalid JSX expression";

  // Caller already consumed '<'
  if (next_web_token(s)) goto fail;
  if (!token_is_ident(s->token.val)) {
    errmsg = "Expecting tag name";
    goto fail;
  }

  tag_atom = JS_DupAtom(s->ctx,s->token.u.ident.atom);
  tag = JS_AtomToString(s->ctx,tag_atom);
  if (JS_IsException(tag)) goto fail;

  /* Keep the upstream predefined atom table independent of JSX support. */
  JSAtom factory = JS_NewAtom(s->ctx, "JSX");
  if (factory == JS_ATOM_NULL)
    goto fail;
  emit_op(s, OP_scope_get_var);
  emit_atom(s, factory);
  JS_FreeAtom(s->ctx, factory);
  emit_u16(s, JSX_GLOBAL_SCOPE);

  char buf[ATOM_GET_STR_BUF_SIZE];
  const char* tag_chars = JS_AtomGetStr(s->ctx, buf, countof(buf), tag_atom);

  // check for tag name starting from capital letter
  uint32_t res[3] = {0};
  lre_case_conv(res, tag_chars[0], 1);

  if (res[0] != tag_chars[0]) { // tag name starts from upper case.
    emit_op(s, OP_scope_get_var);
    emit_atom(s, tag_atom);
    emit_u16(s, s->cur_func->scope_level);
  }
  else {
    if (emit_push_const(s, tag, 0))
      goto fail;
  }

  // parse attributes

  if (next_web_token(s)) goto fail;

  emit_op(s, OP_object);

  while (s->token.val != '>') {

    if (s->token.val == '/') {
      if (next_token(s))
        goto fail;

      if (s->token.val != '>') {
        errmsg = "expecting '>'";
        goto fail;
      }
      goto GENERATE_KIDS;
    }

    if (s->token.val == '{') // <a {atts}>foo</a>
    {
      if (next_token(s))
        goto fail;
      if (js_parse_assign_expr(s))
        goto fail;
      if (s->token.val != '}') {
        errmsg = "expecting '}'";
        goto fail;
      }

      emit_op(s, OP_null);  /* dummy excludeList */
      emit_op(s, OP_copy_data_properties);
      emit_u8(s, 2 | (1 << 2) | (0 << 5));
      emit_op(s, OP_drop); /* pop excludeList */
      emit_op(s, OP_drop); /* pop src object */

      if (next_web_token(s))
        goto fail;

      continue;
    }
    else if (token_is_ident(s->token.val))
    {
      /* keywords and reserved words have a valid atom */
      attr_name = JS_DupAtom(s->ctx, s->token.u.ident.atom);
      if (next_token(s))
        goto fail;
    }

    else {
      errmsg = "expected JSX attribute name";
      goto fail;
    }
    if (js_parse_expect(s, '='))
      goto fail;

    if (s->token.val == TOK_STRING) {
      attr_value = s->token.u.str.str;

      if (emit_push_const(s, attr_value, 0))
        goto fail;

    }
    else if (s->token.val == '{')
    {
      if (next_token(s))
        goto fail;
      if (js_parse_assign_expr(s))
        goto fail;
      if (s->token.val != '}') {
        errmsg = "expecting '}'";
        goto fail;
      }
    }

    else {
      errmsg = "expected JSX attribute value";
      goto fail;
    }
    set_object_name(s, attr_name);
    emit_op(s, OP_define_field);
    emit_atom(s, attr_name);
    JS_FreeAtom(s->ctx, attr_name);
    attr_name = JS_ATOM_NULL;

    if (next_web_token(s))
      goto fail;
  }

  // parse content of the element

  for (;;) {
    const uint8_t *start = s->buf_ptr, *p = start;
    while (p < s->buf_end && *p != '<' && *p != '{')
      p++;
    if (p == s->buf_end) {
      errmsg = "unterminated JSX element";
      goto fail;
    }
    s->buf_ptr = p;
    if (has_jsx_text(start, p)) {
      JSValue str = JS_NewStringLen(s->ctx, (const char *)start, p - start);
      if (JS_IsException(str))
        goto fail;
      int rc = emit_push_const(s, str, 1);
      JS_FreeValue(s->ctx, str);
      if (rc < 0)
        goto fail;
      ++kids_count;
    }
    if (kids_count > UINT16_MAX ||
        (kids_count == UINT16_MAX && (*p != '<' || p + 1 >= s->buf_end || p[1] != '/'))) {
      errmsg = "too many JSX children";
      goto fail;
    }
    if (next_token(s))
      goto fail;

    if (s->token.val == '<') {
      if (*s->buf_ptr == '/') {
        if (next_token(s)) // skip '/'
          goto fail;
        if (next_web_token(s)) // get tail tag name
          goto fail;
        if (token_is_ident(s->token.val)) {  /* keywords and reserved words have a valid atom */
          if (s->token.u.ident.atom != tag_atom) {
            errmsg = "head and tail tags do not match";
            goto fail;
          }
          if (next_token(s))
            goto fail;
          if (s->token.val != '>') {
            errmsg = "expecting '>' in tail tag";
            goto fail;
          }
          break;
        }
        errmsg = "expected closing JSX tag name";
        goto fail;
      }
      else {
        if (js_parse_jsx_expr(s))
          goto fail;
        ++kids_count;
      }
    }
    else if (s->token.val == '{') {
      if (next_token(s))
        goto fail;
      if (js_parse_assign_expr(s))
        goto fail;
      if (s->token.val != '}') {
        errmsg = "expected '}'";
        goto fail;
      }
      ++kids_count;
    }
  }

GENERATE_KIDS:
  emit_op(s, OP_array_from);
  emit_u16(s, kids_count);

  emit_op(s, OP_call);
  emit_u16(s, 3);

  JS_FreeValue(s->ctx, tag);
  JS_FreeAtom(s->ctx, tag_atom);

  return 0;
fail:
  JS_FreeValue(s->ctx, tag);
  JS_FreeAtom(s->ctx, tag_atom);
  JS_FreeAtom(s->ctx, attr_name);

  return JS_HasException(s->ctx) ? -1 : js_parse_error(s, "%s", errmsg);
}
