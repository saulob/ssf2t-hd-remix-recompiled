DEFINE_REX_FUNC(xstart) {
	REX_FUNC_PROLOGUE();
	// crnot 4*cr1+lt,gt
	// UNIMPLEMENTED: crnot
	REX_UNIMPLEMENTED(0x82001000, "crnot");
	// blr 
	return;
}

DEFINE_REX_FUNC(sub_82001008) {
	REX_FUNC_PROLOGUE();
	// crclr 4*cr1+lt
	// UNIMPLEMENTED: crclr
	REX_UNIMPLEMENTED(0x82001008, "crclr");
	// blr 
	return;
}

DEFINE_REX_FUNC(sub_82001010) {
	REX_FUNC_PROLOGUE();
	// crset 4*cr1+lt
	// UNIMPLEMENTED: crset
	REX_UNIMPLEMENTED(0x82001010, "crset");
	// blr 
	return;
}

DEFINE_REX_FUNC(sub_82001018) {
	REX_FUNC_PROLOGUE();
	// crmove 4*cr1+lt,gt
	// UNIMPLEMENTED: crmove
	REX_UNIMPLEMENTED(0x82001018, "crmove");
	// blr 
	return;
}

DEFINE_REX_FUNC(sub_82001020) {
	REX_FUNC_PROLOGUE();
	// rotld r3,r4,r5
	// UNIMPLEMENTED: rotld
	REX_UNIMPLEMENTED(0x82001020, "rotld");
	// blr 
	return;
}

DEFINE_REX_FUNC(sub_82001028) {
	REX_FUNC_PROLOGUE();
	// rotld. r3,r4,r5
	// UNIMPLEMENTED: rotld.
	REX_UNIMPLEMENTED(0x82001028, "rotld.");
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
	ctx.r3.u64 = REX_QUERY_TIMEBASE();
	// blr 
	return;
}

DEFINE_REX_FUNC(sub_82001040) {
	REX_FUNC_PROLOGUE();
	// mtfsf 128,f1
	ctx.fpscr.StoreToHost((ctx.fpscr.LoadFromHost() & 0xFFFFFFF0) | (ctx.f1.u32 & 0x0000000F));
	// blr 
	return;
}

DEFINE_REX_FUNC(sub_82001048) {
	REX_FUNC_PROLOGUE();
	// mtfsf 1,f1
	ctx.fpscr.StoreToHost((ctx.fpscr.LoadFromHost() & 0x0FFFFFFF) | (ctx.f1.u32 & 0xF0000000));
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
