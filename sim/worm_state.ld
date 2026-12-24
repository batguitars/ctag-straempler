/* The WORM's state for the simulator, each file's together, as components/worm/linker.lf does
   for the module: worm_two.c exchanges it between the voices. (worm.c.o, sam.c.o: in a library a member has no path.) */
SECTIONS
{
  .worm_state : ALIGN(16)
  {
    . = ALIGN(16); _worm_worm_bss_start = .;
    */worm.c.o(.bss .bss.*)
    [w]orm.c.o(.bss .bss.*)
    . = ALIGN(4); _worm_worm_bss_end = .;
    . = ALIGN(16); _worm_worm_common_start = .;
    */worm.c.o(COMMON)
    [w]orm.c.o(COMMON)
    . = ALIGN(4); _worm_worm_common_end = .;
    . = ALIGN(16); _worm_worm_data_start = .;
    */worm.c.o(.data .data.rel .data.rel.local)
    [w]orm.c.o(.data .data.rel .data.rel.local)
    . = ALIGN(4); _worm_worm_data_end = .;
    . = ALIGN(16); _worm_tms5200x_bss_start = .;
    *tms5200x.c.o(.bss .bss.*)
    . = ALIGN(4); _worm_tms5200x_bss_end = .;
    . = ALIGN(16); _worm_tms5200x_common_start = .;
    *tms5200x.c.o(COMMON)
    . = ALIGN(4); _worm_tms5200x_common_end = .;
    . = ALIGN(16); _worm_tms5200x_data_start = .;
    *tms5200x.c.o(.data .data.rel .data.rel.local)
    . = ALIGN(4); _worm_tms5200x_data_end = .;
    . = ALIGN(16); _worm_sp0256_bss_start = .;
    *sp0256.c.o(.bss .bss.*)
    . = ALIGN(4); _worm_sp0256_bss_end = .;
    . = ALIGN(16); _worm_sp0256_common_start = .;
    *sp0256.c.o(COMMON)
    . = ALIGN(4); _worm_sp0256_common_end = .;
    . = ALIGN(16); _worm_sp0256_data_start = .;
    *sp0256.c.o(.data .data.rel .data.rel.local)
    . = ALIGN(4); _worm_sp0256_data_end = .;
    . = ALIGN(16); _worm_sp0256bend_bss_start = .;
    *sp0256bend.c.o(.bss .bss.*)
    . = ALIGN(4); _worm_sp0256bend_bss_end = .;
    . = ALIGN(16); _worm_sp0256bend_common_start = .;
    *sp0256bend.c.o(COMMON)
    . = ALIGN(4); _worm_sp0256bend_common_end = .;
    . = ALIGN(16); _worm_sp0256bend_data_start = .;
    *sp0256bend.c.o(.data .data.rel .data.rel.local)
    . = ALIGN(4); _worm_sp0256bend_data_end = .;
    . = ALIGN(16); _worm_newvotrax_bss_start = .;
    *newvotrax.c.o(.bss .bss.*)
    . = ALIGN(4); _worm_newvotrax_bss_end = .;
    . = ALIGN(16); _worm_newvotrax_common_start = .;
    *newvotrax.c.o(COMMON)
    . = ALIGN(4); _worm_newvotrax_common_end = .;
    . = ALIGN(16); _worm_newvotrax_data_start = .;
    *newvotrax.c.o(.data .data.rel .data.rel.local)
    . = ALIGN(4); _worm_newvotrax_data_end = .;
    . = ALIGN(16); _worm_sam_bss_start = .;
    */sam.c.o(.bss .bss.*)
    [s]am.c.o(.bss .bss.*)
    . = ALIGN(4); _worm_sam_bss_end = .;
    . = ALIGN(16); _worm_sam_common_start = .;
    */sam.c.o(COMMON)
    [s]am.c.o(COMMON)
    . = ALIGN(4); _worm_sam_common_end = .;
    . = ALIGN(16); _worm_sam_data_start = .;
    */sam.c.o(.data .data.rel .data.rel.local)
    [s]am.c.o(.data .data.rel .data.rel.local)
    . = ALIGN(4); _worm_sam_data_end = .;
    . = ALIGN(16); _worm_render_bss_start = .;
    *render.c.o(.bss .bss.*)
    . = ALIGN(4); _worm_render_bss_end = .;
    . = ALIGN(16); _worm_render_common_start = .;
    *render.c.o(COMMON)
    . = ALIGN(4); _worm_render_common_end = .;
    . = ALIGN(16); _worm_render_data_start = .;
    *render.c.o(.data .data.rel .data.rel.local)
    . = ALIGN(4); _worm_render_data_end = .;
    . = ALIGN(16); _worm_digitalker_bss_start = .;
    *digitalker.c.o(.bss .bss.*)
    . = ALIGN(4); _worm_digitalker_bss_end = .;
    . = ALIGN(16); _worm_digitalker_common_start = .;
    *digitalker.c.o(COMMON)
    . = ALIGN(4); _worm_digitalker_common_end = .;
    . = ALIGN(16); _worm_digitalker_data_start = .;
    *digitalker.c.o(.data .data.rel .data.rel.local)
    . = ALIGN(4); _worm_digitalker_data_end = .;
    . = ALIGN(16); _worm_elements_bss_start = .;
    *elements.c.o(.bss .bss.*)
    . = ALIGN(4); _worm_elements_bss_end = .;
    . = ALIGN(16); _worm_elements_common_start = .;
    *elements.c.o(COMMON)
    . = ALIGN(4); _worm_elements_common_end = .;
    . = ALIGN(16); _worm_elements_data_start = .;
    *elements.c.o(.data .data.rel .data.rel.local)
    . = ALIGN(4); _worm_elements_data_end = .;
    . = ALIGN(16); _worm_elements_2005_bss_start = .;
    *elements_2005.c.o(.bss .bss.*)
    . = ALIGN(4); _worm_elements_2005_bss_end = .;
    . = ALIGN(16); _worm_elements_2005_common_start = .;
    *elements_2005.c.o(COMMON)
    . = ALIGN(4); _worm_elements_2005_common_end = .;
    . = ALIGN(16); _worm_elements_2005_data_start = .;
    *elements_2005.c.o(.data .data.rel .data.rel.local)
    . = ALIGN(4); _worm_elements_2005_data_end = .;
    . = ALIGN(16); _worm_holmes_bss_start = .;
    *holmes.c.o(.bss .bss.*)
    . = ALIGN(4); _worm_holmes_bss_end = .;
    . = ALIGN(16); _worm_holmes_common_start = .;
    *holmes.c.o(COMMON)
    . = ALIGN(4); _worm_holmes_common_end = .;
    . = ALIGN(16); _worm_holmes_data_start = .;
    *holmes.c.o(.data .data.rel .data.rel.local)
    . = ALIGN(4); _worm_holmes_data_end = .;
    . = ALIGN(16); _worm_holmes_2005_bss_start = .;
    *holmes_2005.c.o(.bss .bss.*)
    . = ALIGN(4); _worm_holmes_2005_bss_end = .;
    . = ALIGN(16); _worm_holmes_2005_common_start = .;
    *holmes_2005.c.o(COMMON)
    . = ALIGN(4); _worm_holmes_2005_common_end = .;
    . = ALIGN(16); _worm_holmes_2005_data_start = .;
    *holmes_2005.c.o(.data .data.rel .data.rel.local)
    . = ALIGN(4); _worm_holmes_2005_data_end = .;
    . = ALIGN(16); _worm_opsynth_bss_start = .;
    *opsynth.c.o(.bss .bss.*)
    . = ALIGN(4); _worm_opsynth_bss_end = .;
    . = ALIGN(16); _worm_opsynth_common_start = .;
    *opsynth.c.o(COMMON)
    . = ALIGN(4); _worm_opsynth_common_end = .;
    . = ALIGN(16); _worm_opsynth_data_start = .;
    *opsynth.c.o(.data .data.rel .data.rel.local)
    . = ALIGN(4); _worm_opsynth_data_end = .;
    . = ALIGN(16); _worm_nsynth_bss_start = .;
    *nsynth.c.o(.bss .bss.*)
    . = ALIGN(4); _worm_nsynth_bss_end = .;
    . = ALIGN(16); _worm_nsynth_common_start = .;
    *nsynth.c.o(COMMON)
    . = ALIGN(4); _worm_nsynth_common_end = .;
    . = ALIGN(16); _worm_nsynth_data_start = .;
    *nsynth.c.o(.data .data.rel .data.rel.local)
    . = ALIGN(4); _worm_nsynth_data_end = .;
    . = ALIGN(16); _worm_def_pars_bss_start = .;
    *def_pars.c.o(.bss .bss.*)
    . = ALIGN(4); _worm_def_pars_bss_end = .;
    . = ALIGN(16); _worm_def_pars_common_start = .;
    *def_pars.c.o(COMMON)
    . = ALIGN(4); _worm_def_pars_common_end = .;
    . = ALIGN(16); _worm_def_pars_data_start = .;
    *def_pars.c.o(.data .data.rel .data.rel.local)
    . = ALIGN(4); _worm_def_pars_data_end = .;
    . = ALIGN(16); _worm_parwave_bss_start = .;
    *parwave.c.o(.bss .bss.*)
    . = ALIGN(4); _worm_parwave_bss_end = .;
    . = ALIGN(16); _worm_parwave_common_start = .;
    *parwave.c.o(COMMON)
    . = ALIGN(4); _worm_parwave_common_end = .;
    . = ALIGN(16); _worm_parwave_data_start = .;
    *parwave.c.o(.data .data.rel .data.rel.local)
    . = ALIGN(4); _worm_parwave_data_end = .;
    . = ALIGN(16); _worm_simpleklatt_bss_start = .;
    *simpleklatt.c.o(.bss .bss.*)
    . = ALIGN(4); _worm_simpleklatt_bss_end = .;
    . = ALIGN(16); _worm_simpleklatt_common_start = .;
    *simpleklatt.c.o(COMMON)
    . = ALIGN(4); _worm_simpleklatt_common_end = .;
    . = ALIGN(16); _worm_simpleklatt_data_start = .;
    *simpleklatt.c.o(.data .data.rel .data.rel.local)
    . = ALIGN(4); _worm_simpleklatt_data_end = .;
    . = ALIGN(16); _worm_nvp_bss_start = .;
    *nvp.c.o(.bss .bss.*)
    . = ALIGN(4); _worm_nvp_bss_end = .;
    . = ALIGN(16); _worm_nvp_common_start = .;
    *nvp.c.o(COMMON)
    . = ALIGN(4); _worm_nvp_common_end = .;
    . = ALIGN(16); _worm_nvp_data_start = .;
    *nvp.c.o(.data .data.rel .data.rel.local)
    . = ALIGN(4); _worm_nvp_data_end = .;
  }
}
INSERT AFTER .data;
