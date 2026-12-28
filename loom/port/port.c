/* JT-80x0. Appended to loom/mv_loom.c, which takes in firmware/src/mvance.c whole.
 * Line numbers: 4.6.
 * ids 0..151 UPPER, 200..351 LOWER (id - 200): enum mv_param_id (firmware/gen/mv_params.h:37); name and limits
 *   MV_PARAMS[id] (:217). Only the parameters with a JP CC (.cc) answer: those a knob or MIDI already moves live. Write:
 *   mv_param_set, as the panel (mv_ui.c:1034) and MIDI (mv_cc_apply) do; the engine reads the bytes live each block.
 * id 402 BALANCE, eng.perf[MV_PF_BAL] (mv_perf.h:12), 0..127. ids 500..505 REVERB, eng.rvb[MV_RV_*] (mv_reverb.h:36), 0..127
 *   and written as mv_ui.c:1021 does. id 510 TEMPO, 40..240 (TEMPO_MIN / MAX), as mv_ui.c:1008.
 * ids 600..607 signals the engine keeps for itself and the lights (mv_part_t, mv_voice_t, mv_seq_t).
 * Which sound each part holds: 1 UPPER, 2 LOWER, 3 the performance; 0 REVERB and TEMPO, which no load rewrites. Loads:
 *   prog_to_engine (mvance.c:581) rewrites 1, 2 and 3: PRESETS and a program change (prog_select), SAVE > FACTORY on the
 *   program playing, the factory-bank question, a SysEx program (none reaches the Loom), and power-on. SAVE > INIT (:1450)
 *   rewrites the part being edited: 1, 2 or both. Counts: loom_loads (mv_loom.h), ids 620..622.
 * Copies, which take the kept values (mv_loom.h): SAVE > WRITE (:1434), the snapshot the sequencer's STOP goes back to
 *   (auto_forget, :511), the settings record (REVERB, TEMPO).
 * Left out: LOWER's TONE, MULTI-FX and DELAY (UPPER's set the one FX chain: mv_ui.c:193 fx_byte); waves, filter and FX types,
 *   MONO / LEGATO / UNISON / VOICES (a change cuts or swaps voices); LFO 2 DEPSEL (stored only); the JP CONTROL / VELOCITY
 *   offsets; the arp; MIDI, KEYS, screen and sequencer settings; SAVE, clips, links. */
static int lo_env(int f)                        /* UPPER's loudest voice: its amp (0) or filter (1) envelope, 0..1000 */
{
    uint32_t i; int32_t m = 0;
    for (i = eng.part[0].v0; i < (uint32_t)eng.part[0].v0 + eng.part[0].nvp; i++) {
        int32_t l = f ? eng.v[i].fenv.level : eng.v[i].aenv.level;
        if (l > m) m = l;
    }
    m = (int32_t)(((int64_t)m * 1000) >> 30);
    return m > 1000 ? 1000 : m < 0 ? 0 : m;
}
static int lo_note(void)                        /* the newest note UPPER started */
{
    uint32_t i, a = 0; int n = 0;
    for (i = eng.part[0].v0; i < (uint32_t)eng.part[0].v0 + eng.part[0].nvp; i++) if (eng.v[i].age >= a && eng.v[i].age) { a = eng.v[i].age; n = eng.v[i].note; }
    return n > 127 ? 127 : n;
}
static int lo_gate(void)
{
    uint32_t i;
    for (i = eng.part[0].v0; i < (uint32_t)eng.part[0].v0 + eng.part[0].nvp; i++) if (eng.v[i].gate) return 1;
    return 0;
}
JACK {
 int part=0;
 uint32_t lo=id>=200u&&id<200u+MV_NPARAMS, k=lo?id-200u:id;
 if(k<MV_NPARAMS && (lo||id<MV_NPARAMS) && MV_PARAMS[k].cc!=MV_NONE && !(lo&&k>=MV_P_TONE_BASS&&k<=MV_P_DLY_LEVEL)){
  mv_patch_t *t=lo?&eng.lower:&eng.patch;
  uint32_t p=lo?LOOM_P_LO:LOOM_P_UP;
  part=(int)p+1;
  PORT(MV_PARAMS[k].label,MV_PARAMS[k].min,MV_PARAMS[k].max,mv_param_get(t,k),
   LOOM_KEEP(loom_held[p][k],loom_base[p][k],(uint8_t)mv_param_get(t,k),mv_param_set(t,k,value),value==loom_base[p][k]),1);
 }
 if(id==402u){part=3;PORT("BALANCE",0,127,eng.perf[MV_PF_BAL],
   LOOM_KEEP(loom_held[2][MV_PF_BAL],loom_base[2][MV_PF_BAL],eng.perf[MV_PF_BAL],eng.perf[MV_PF_BAL]=(uint8_t)value,value==loom_base[2][MV_PF_BAL]),1);}
 if(id>=500u&&id<506u){static const char *const N[]={"REV LEVEL","REV SIZE","REV HIDAMP","REV LODAMP","REV LOWPASS","REV HIPASS"};
  k=id-500u;PORT(N[k],0,127,eng.rvb[k],LOOM_KEEP(loom_held[LOOM_P_GL][k],loom_base[LOOM_P_GL][k],eng.rvb[k],eng.rvb[k]=(uint8_t)value,value==loom_base[LOOM_P_GL][k]),1);}
 switch(id){
 case 510:PORT("TEMPO",40,240,eng.tempo,LOOM_KEEP(loom_held[LOOM_P_GL][LOOM_GL_TEMPO],loom_base[LOOM_P_GL][LOOM_GL_TEMPO],eng.tempo,eng.tempo=(uint8_t)value,value==loom_base[LOOM_P_GL][LOOM_GL_TEMPO]),1);
 case 600:part=1;JACK_OUT("LFO1",-32768,32767,eng.part[0].lfo1.unit);
 case 601:part=1;JACK_OUT("LFO2",-32768,32767,eng.part[0].lfo2.unit);
 case 602:part=1;JACK_OUT("AMP ENV",0,1000,lo_env(0));
 case 603:part=1;JACK_OUT("FILTER ENV",0,1000,lo_env(1));
 case 604:part=1;JACK_OUT("NOTE",0,127,lo_note());
 case 605:part=1;JACK_OUT("GATE",0,1,lo_gate());
 case 606:JACK_OUT("SIXTEENTH",0,15,eng.seq_live?(int)(eng.seq.ticks/(MV_SEQ_PPQN/4u)&15u):0);
 case 607:JACK_OUT("RUNNING",0,1,eng.seq_run!=0);
 case 620:part=1;JACK_OUT("UPPER LOADS",0,1000000,(int)(loom_loads[0]%1000001u));
 case 621:part=2;JACK_OUT("LOWER LOADS",0,1000000,(int)(loom_loads[1]%1000001u));
 case 622:part=3;JACK_OUT("PERF LOADS",0,1000000,(int)(loom_loads[2]%1000001u));
 }
 return 0;
}
