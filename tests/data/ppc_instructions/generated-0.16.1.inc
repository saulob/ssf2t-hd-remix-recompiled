DEFINE_REX_FUNC(xstart) {
	REX_FUNC_PROLOGUE();
	// crnot 4*cr1+lt,gt
	ctx.cr1.lt = !(ctx.cr0.gt | ctx.cr0.gt);
	// blr 
	return;
}

DEFINE_REX_FUNC(sub_82001008) {
	REX_FUNC_PROLOGUE();
	// crclr 4*cr1+lt
	ctx.cr1.lt = ctx.cr1.lt ^ ctx.cr1.lt;
	// blr 
	return;
}

DEFINE_REX_FUNC(sub_82001010) {
	REX_FUNC_PROLOGUE();
	// crset 4*cr1+lt
	ctx.cr1.lt = !(ctx.cr1.lt ^ ctx.cr1.lt);
	// blr 
	return;
}

DEFINE_REX_FUNC(sub_82001018) {
	REX_FUNC_PROLOGUE();
	// crmove 4*cr1+lt,gt
	ctx.cr1.lt = ctx.cr0.gt | ctx.cr0.gt;
	// blr 
	return;
}

DEFINE_REX_FUNC(sub_82001020) {
	REX_FUNC_PROLOGUE();
	// rotld r3,r4,r5
	ctx.r3.u64 = __builtin_rotateleft64(ctx.r4.u64, ctx.r5.u8 & 0x3F) & 0xFFFFFFFFFFFFFFFF;
	// blr 
	return;
}

DEFINE_REX_FUNC(sub_82001028) {
	REX_FUNC_PROLOGUE();
	// rotld. r3,r4,r5
	ctx.r3.u64 = __builtin_rotateleft64(ctx.r4.u64, ctx.r5.u8 & 0x3F) & 0xFFFFFFFFFFFFFFFF;
	ctx.cr0.Compare<i32>(ctx.r3.s32, 0, ctx.xer);
	// blr 
	return;
}

DEFINE_REX_FUNC(sub_82001030) {
	REX_FUNC_PROLOGUE();
	// mftb r3
	ctx.r3.u64 = REX_QUERY_TIMEBASE();
	// blr 
	return;
}

DEFINE_REX_FUNC(sub_82001038) {
	REX_FUNC_PROLOGUE();
	// mftb r3,269
	ctx.r3.u64 = REX_QUERY_TIMEBASE() >> 32;
	// blr 
	return;
}

DEFINE_REX_FUNC(sub_82001040) {
	REX_FUNC_PROLOGUE();
	// mtfsf 128,f1
	ctx.fpscr.StoreToHost((ctx.fpscr.LoadFromHost() & 0x0FFFFFFF) | (ctx.f1.u32 & 0xF0000000));
	// blr 
	return;
}

DEFINE_REX_FUNC(sub_82001048) {
	REX_FUNC_PROLOGUE();
	// mtfsf 1,f1
	ctx.fpscr.StoreToHost((ctx.fpscr.LoadFromHost() & 0xFFFFFFF0) | (ctx.f1.u32 & 0x0000000F));
	// blr 
	return;
}

DEFINE_REX_FUNC(sub_82001050) {
	REX_FUNC_PROLOGUE();
	// mtfsf 255,f1
	ctx.fpscr.StoreToHost(ctx.f1.u32);
	// blr 
	return;
}
