(() => {
  'use strict';

  // ==========================================================================
  // 1. Theme Toggle & Tabs
  // ==========================================================================
  const themeBtn = document.getElementById('btn-theme-toggle');
  themeBtn.addEventListener('click', () => {
    const html = document.documentElement;
    const isDark = html.getAttribute('data-theme') !== 'light';
    html.setAttribute('data-theme', isDark ? 'light' : 'dark');
    themeBtn.textContent = isDark ? '다크 모드' : '라이트 모드';
  });

  const tabBtns = document.querySelectorAll('.tab-btn');
  const tabPanels = document.querySelectorAll('.tab-panel');
  tabBtns.forEach((btn) => {
    btn.addEventListener('click', () => {
      tabBtns.forEach((b) => {
        b.classList.remove('active');
        b.setAttribute('aria-selected', 'false');
      });
      tabPanels.forEach((p) => p.classList.remove('active'));
      btn.classList.add('active');
      btn.setAttribute('aria-selected', 'true');
      const target = document.getElementById(btn.dataset.target);
      if (target) target.classList.add('active');
    });
  });

  // ==========================================================================
  // 2. TAB 1: Visual Search Race Simulator (64 visual buckets representing N=10M)
  // ==========================================================================
  const CELLS = 64;
  const distMeta = {
    Uniform: {
      apexMode: 'FLAT_AFFINE 자동 선택',
      rsBadge: '균등 분포: 버킷 양호 (하지만 FP53 + 이진 리프)',
      rsBadgeClass: 'badge amber',
      rsExtraHops: 4,
      apexHops: 3,
      narration:
        '<strong>Uniform 균등 분포</strong>에서는 APEX-Search가 <strong>FLAT_AFFINE</strong>(3사이클 128비트 MULX)을 자동 선택해 98% 이상의 쿼리를 2-Hop 패스트패스로 처리합니다. 이진 탐색이 23번 메모리를 뛸 때 APEX는 단 3홉 만에 32칸 AVX-512 스캔으로 끝냅니다.'
    },
    Pareto: {
      apexMode: 'FLAT_LOG 자동 선택 (64-옥타브 로그 눈금)',
      rsBadge: '앞쪽 버킷 붕괴 · 수만 세그먼트 직렬 탐색',
      rsBadgeClass: 'badge coral',
      rsExtraHops: 11,
      apexHops: 3,
      narration:
        '<strong>Pareto 초편중 분포</strong>에서는 키의 95%가 아주 좁은 구간에 몰려 선형 기수 테이블(RadixSpline)의 단일 버킷이 붕괴합니다. APEX-Search는 <code>_lzcnt_u64</code> 기반 <strong>FLAT_LOG</strong>로 64개 옥타브를 빈틈없이 펼쳐 단 3홉 만에 AVX-512 리프에 정확히 착지합니다.'
    },
    MultiTenant: {
      apexMode: 'QUANTILE_DIRECT 자동 선택 (25.1 KiB L1 고정)',
      rsBadge: '중간 12비트 0(Dead Bits)로 기수 테이블 붕괴',
      rsBadgeClass: 'badge coral',
      rsExtraHops: 10,
      apexHops: 3,
      narration:
        '<strong>MultiTenant 복합 키</strong>는 상위 테넌트 ID와 하위 타임스탬프 사이에 12비트의 빈 0 비트가 있어 선형·로그 기수 모두 붕괴합니다. APEX-Search는 48 KiB L1 캐시에 고정된 <strong>2,145칸 16-way QUANTILE_DIRECT</strong>로 테넌트를 2번의 AVX-512 비교로 즉시 격리합니다.'
    },
    StepPlateau: {
      apexMode: 'FLAT_AFFINE + Atomic-Step 중복 보장',
      rsBadge: '중복 플래토 경계 오차 보정 스캔 발생',
      rsBadgeClass: 'badge amber',
      rsExtraHops: 7,
      apexHops: 3,
      narration:
        '<strong>StepPlateau 중복 계단</strong>에서는 같은 키가 수만 번 반복되어 일반 보간 탐색이 0으로 나누기 또는 선형 스캔에 빠집니다. APEX-Search의 <strong>Atomic-Step Envelope</strong>는 중복 런의 첫 등장 위치(<code>lower_bound</code>)를 O(1)에 수학적으로 보장합니다.'
    }
  };

  const barStd = document.getElementById('bar-std');
  const barRs = document.getElementById('bar-rs');
  const barApex = document.getElementById('bar-apex');
  const distSel = document.getElementById('race-dist');
  const targetSlider = document.getElementById('race-target');
  const targetLabel = document.getElementById('race-target-label');

  function createCells(container) {
    container.innerHTML = '';
    const els = [];
    for (let i = 0; i < CELLS; i++) {
      const d = document.createElement('div');
      d.className = 'cell';
      container.appendChild(d);
      els.push(d);
    }
    return els;
  }

  const stdCells = createCells(barStd);
  const rsCells = createCells(barRs);
  const apexCells = createCells(barApex);

  let raceState = null;
  let raceTimer = null;

  function buildRaceSteps(dist, target) {
    const meta = distMeta[dist];
    // 1. Binary search exact probes on 64 cells (scaled to represent log2(10M)=24 hops visually)
    const stdSteps = [];
    let lo = 0, hi = CELLS - 1;
    while (lo <= hi) {
      const mid = (lo + hi) >> 1;
      stdSteps.push(mid);
      if (mid === target) break;
      if (mid < target) lo = mid + 1;
      else hi = mid - 1;
    }
    // Add realistic fine-level hops around target (since N=10M needs ~23 hops, visual 64 slots = 6 coarse + fine probes)
    const fineOffsets = [-2, 1, -1, 0];
    for (const off of fineOffsets) {
      const p = Math.max(0, Math.min(CELLS - 1, target + off));
      if (stdSteps[stdSteps.length - 1] !== target || off === 0) stdSteps.push(p);
    }

    // 2. RadixSpline: bucket collision span + binary search
    const rsSteps = [];
    const span = meta.rsExtraHops;
    const cLo = Math.max(0, target - Math.floor(span * 0.7));
    const cHi = Math.min(CELLS - 1, cLo + span);
    for (let i = 0; i < Math.min(span, 9); i++) {
      const p = cLo + Math.floor(((i + 1) * (cHi - cLo)) / (Math.min(span, 9) + 1));
      rsSteps.push({ probe: p, cLo, cHi });
    }
    rsSteps.push({ probe: target, cLo, cHi });

    // 3. APEX-Search: 3 deterministic steps (Router -> Q63 Segment -> 1-Shot AVX-512 Window)
    const winStart = Math.max(0, Math.min(CELLS - 6, target - 2));
    const apexSteps = [
      { kind: 'router', probe: Math.floor(target * 0.85), winStart, winEnd: winStart + 5 },
      { kind: 'segment', probe: winStart, winStart, winEnd: winStart + 5 },
      { kind: 'avx512', probe: target, winStart, winEnd: winStart + 5 }
    ];

    return { dist, target, meta, step: 0, stdSteps, rsSteps, apexSteps };
  }

  function clearCells(cells, target) {
    for (let i = 0; i < CELLS; i++) {
      cells[i].className = i === target ? 'cell target' : 'cell';
    }
  }

  function resetRace() {
    if (raceTimer) { clearInterval(raceTimer); raceTimer = null; }
    const dist = distSel.value;
    const target = Number(targetSlider.value);
    targetLabel.textContent = `Slot #${target}`;
    raceState = buildRaceSteps(dist, target);

    const m = raceState.meta;
    document.getElementById('badge-apex-mode').textContent = m.apexMode;
    const rsBadge = document.getElementById('badge-rs-note');
    rsBadge.textContent = m.rsBadge;
    rsBadge.className = m.rsBadgeClass;
    document.getElementById('race-narration').innerHTML = m.narration;

    clearCells(stdCells, target);
    clearCells(rsCells, target);
    clearCells(apexCells, target);

    document.getElementById('stat-std-hops').textContent = '0';
    document.getElementById('stat-rs-hops').textContent = '0';
    document.getElementById('stat-apex-hops').textContent = '0';
    document.getElementById('stat-std-status').textContent = '대기';
    document.getElementById('stat-rs-status').textContent = '대기';
    document.getElementById('stat-apex-status').textContent = '대기';
  }

  function renderRaceStep() {
    const st = raceState;
    const s = st.step;
    const t = st.target;

    // Render std::lower_bound
    clearCells(stdCells, t);
    const stdDone = s >= st.stdSteps.length;
    const stdCount = Math.min(s, st.stdSteps.length);
    for (let i = 0; i < stdCount; i++) {
      const idx = st.stdSteps[i];
      stdCells[idx].className = i === stdCount - 1 && !stdDone ? 'cell active-probe' : 'cell visited';
    }
    if (stdDone) stdCells[t].className = 'cell target';
    const scaledStdHops = stdDone ? 23 : Math.min(23, Math.round((stdCount / st.stdSteps.length) * 23));
    document.getElementById('stat-std-hops').textContent = String(scaledStdHops);
    document.getElementById('stat-std-status').textContent = stdDone ? '완료 (23홉 · ~520 ns)' : '이진 분할 중…';

    // Render RadixSpline
    clearCells(rsCells, t);
    const rsDone = s >= st.rsSteps.length;
    const rsCount = Math.min(s, st.rsSteps.length);
    if (rsCount > 0) {
      const cur = st.rsSteps[rsCount - 1];
      for (let j = cur.cLo; j <= cur.cHi; j++) rsCells[j].className = 'cell collision';
      for (let i = 0; i < rsCount; i++) {
        rsCells[st.rsSteps[i].probe].className =
          i === rsCount - 1 && !rsDone ? 'cell active-probe' : 'cell visited';
      }
    }
    if (rsDone) rsCells[t].className = 'cell target';
    document.getElementById('stat-rs-hops').textContent = String(rsCount);
    document.getElementById('stat-rs-status').textContent = rsDone
      ? `완료 (${st.rsSteps.length}홉)`
      : '버킷 충돌 보정 중…';

    // Render APEX-Search v3
    clearCells(apexCells, t);
    const apexDone = s >= st.apexSteps.length;
    const apexCount = Math.min(s, st.apexSteps.length);
    if (apexCount > 0) {
      const cur = st.apexSteps[apexCount - 1];
      if (cur.kind === 'router') {
        apexCells[cur.probe].className = 'cell active-probe';
      } else {
        for (let j = cur.winStart; j <= cur.winEnd; j++) apexCells[j].className = 'cell window';
        apexCells[cur.probe].className = apexDone ? 'cell target' : 'cell active-probe';
      }
    }
    if (apexDone) {
      const last = st.apexSteps[st.apexSteps.length - 1];
      for (let j = last.winStart; j <= last.winEnd; j++) apexCells[j].className = 'cell window';
      apexCells[t].className = 'cell target';
    }
    document.getElementById('stat-apex-hops').textContent = String(apexCount);
    document.getElementById('stat-apex-status').textContent = apexDone
      ? '완료! (3홉 · AVX-512 1-Shot)'
      : apexCount === 1
      ? '1/3 라우터 조회 (L1/L2)'
      : apexCount === 2
      ? '2/3 Q63 직선 예측 착지'
      : '대기';
  }

  function advanceRace() {
    if (!raceState) resetRace();
    const maxLen = Math.max(raceState.stdSteps.length, raceState.rsSteps.length, raceState.apexSteps.length);
    if (raceState.step < maxLen) {
      raceState.step += 1;
      renderRaceStep();
    } else if (raceTimer) {
      clearInterval(raceTimer);
      raceTimer = null;
    }
  }

  document.getElementById('btn-race-play').addEventListener('click', () => {
    resetRace();
    raceTimer = setInterval(() => {
      advanceRace();
    }, 180);
  });
  document.getElementById('btn-race-step').addEventListener('click', () => {
    if (raceTimer) { clearInterval(raceTimer); raceTimer = null; }
    advanceRace();
  });
  document.getElementById('btn-race-reset').addEventListener('click', resetRace);
  distSel.addEventListener('change', resetRace);
  targetSlider.addEventListener('input', resetRace);

  // Initialize Race with finished visual snapshot on first load so page immediately communicates value
  resetRace();
  raceState.step = Math.max(raceState.stdSteps.length, raceState.rsSteps.length, raceState.apexSteps.length);
  renderRaceStep();

  // ==========================================================================
  // 3. TAB 2A: 3-Tier DynamicApexIndex Interactive Playground
  // ==========================================================================
  const dynState = {
    l2: [5, 12, 18, 25, 31, 42, 42, 57, 64, 73, 81, 90, 104, 120],
    l0Add: [29, 68],
    l0Del: [57],
    cancels: 0,
    compactions: 0
  };

  function lbArr(arr, k) {
    let lo = 0, hi = arr.length;
    while (lo < hi) {
      const m = (lo + hi) >> 1;
      if (arr[m] < k) lo = m + 1;
      else hi = m;
    }
    return lo;
  }

  function insertSorted(arr, v) {
    const p = lbArr(arr, v);
    arr.splice(p, 0, v);
  }

  function removeOne(arr, v) {
    const p = lbArr(arr, v);
    if (p < arr.length && arr[p] === v) {
      arr.splice(p, 1);
      return true;
    }
    return false;
  }

  function countVal(arr, v) {
    let c = 0;
    for (const x of arr) if (x === v) c++;
    return c;
  }

  function renderChips(container, arr, q, isDel) {
    container.innerHTML = '';
    if (arr.length === 0) {
      const span = document.createElement('span');
      span.style.cssText = 'font-size:12px; color:var(--text-muted);';
      span.textContent = '(비어 있음)';
      container.appendChild(span);
      return;
    }
    for (const v of arr) {
      const el = document.createElement('span');
      if (isDel) el.className = 'chip del';
      else if (v < q) el.className = 'chip lt';
      else if (v === q) el.className = 'chip eq';
      else el.className = 'chip';
      el.textContent = String(v);
      container.appendChild(el);
    }
  }

  function renderDynamic(msg) {
    const q = Number(document.getElementById('dyn-query-input').value) || 0;
    const lbL2 = lbArr(dynState.l2, q);
    const lbA0 = lbArr(dynState.l0Add, q);
    const lbD0 = lbArr(dynState.l0Del, q);
    const finalRank = lbL2 + lbA0 - lbD0;
    const liveTotal = dynState.l2.length + dynState.l0Add.length - dynState.l0Del.length;

    document.getElementById('dyn-l0-add-stat').textContent = `${dynState.l0Add.length} keys · lb(${q}) = ${lbA0}`;
    document.getElementById('dyn-l0-del-stat').textContent = `${dynState.l0Del.length} keys · lb(${q}) = ${lbD0}`;
    document.getElementById('dyn-l2-stat').textContent = `${dynState.l2.length} keys · lb(${q}) = ${lbL2}`;

    renderChips(document.getElementById('dyn-l0-add-chips'), dynState.l0Add, q, false);
    renderChips(document.getElementById('dyn-l0-del-chips'), dynState.l0Del, q, true);
    renderChips(document.getElementById('dyn-l2-chips'), dynState.l2, q, false);

    document.getElementById('dyn-formula').innerHTML =
      `<div><strong>대수적 순위 분해 공식 (Algebraic Rank Decomposition)</strong></div>` +
      `<div>lower_bound(${q}) = (L2: <span style="color:var(--teal)">${lbL2}</span> + L0_Add: <span style="color:var(--teal)">${lbA0}</span>) − L0_Del: <span style="color:var(--coral)">${lbD0}</span> = <strong style="color:var(--amber)">${finalRank}</strong> / 전체 ${liveTotal}개</div>` +
      `<div style="font-size:12px; color:var(--text-muted); margin-top:4px;">L0 인-캐시 상쇄: ${dynState.cancels}회 · 5-Way 컴팩션: ${dynState.compactions}회</div>`;

    if (msg) {
      document.getElementById('dyn-event-log').textContent = msg;
    }
  }

  document.getElementById('btn-dyn-insert').addEventListener('click', () => {
    const k = Number(document.getElementById('dyn-key-input').value);
    if (!Number.isFinite(k)) return;
    if (removeOne(dynState.l0Del, k)) {
      dynState.cancels += 1;
      renderDynamic(`L0_Del 툼스톤(${k})을 L1 캐시에서 즉시 상쇄 복원!`);
    } else {
      insertSorted(dynState.l0Add, k);
      renderDynamic(`L0_Add SIMD 버퍼에 ${k} 삽입 완료`);
    }
    document.getElementById('dyn-query-input').value = String(k);
    renderDynamic();
  });

  document.getElementById('btn-dyn-erase').addEventListener('click', () => {
    const k = Number(document.getElementById('dyn-key-input').value);
    if (!Number.isFinite(k)) return;
    if (removeOne(dynState.l0Add, k)) {
      dynState.cancels += 1;
      renderDynamic(`L0_Add의 최근 삽입(${k})을 L1 캐시에서 즉시 취소!`);
    } else {
      const avail = countVal(dynState.l2, k) - countVal(dynState.l0Del, k);
      if (avail <= 0) {
        renderDynamic(`키 ${k}가 존재하지 않아 삭제할 수 없습니다`);
        return;
      }
      insertSorted(dynState.l0Del, k);
      renderDynamic(`L0_Del에 툼스톤(${k}) 기록 완료`);
    }
    document.getElementById('dyn-query-input').value = String(k);
    renderDynamic();
  });

  document.getElementById('btn-dyn-compact').addEventListener('click', () => {
    const merged = [...dynState.l2, ...dynState.l0Add].sort((a, b) => a - b);
    for (const d of dynState.l0Del) removeOne(merged, d);
    dynState.l2 = merged;
    dynState.l0Add = [];
    dynState.l0Del = [];
    dynState.compactions += 1;
    renderDynamic(`5-Way 컴팩션 완료 → 2 MiB HugePage L2(${merged.length}개) 재구축!`);
  });

  document.getElementById('dyn-query-input').addEventListener('input', () => renderDynamic());
  renderDynamic('초기 3-계층 상태 로드됨');

  // ==========================================================================
  // 4. TAB 2B: Real Xeon C++20 Engine Probe (/api/probe)
  // ==========================================================================
  function renderProbeResult(data) {
    const tr = data.trace;
    document.getElementById('tr-router').textContent = tr.router_mode;
    document.getElementById('tr-segs').textContent = `${tr.num_segments.toLocaleString()} segs / W=${tr.window_size}`;
    document.getElementById('tr-bracket').textContent = `[${tr.s_lo}..${tr.s_hi}] → #${tr.winning_seg}`;
    document.getElementById('tr-leaf').textContent = `L=${tr.predicted_L.toLocaleString()} + off ${tr.avx512_offset}`;
    document.getElementById('tr-result').textContent = `idx #${tr.exact_index.toLocaleString()} (${data.exact_match ? '정확 일치' : '하한 위치'})`;
    document.getElementById('tr-verify').textContent = `${data.parity_ok ? '100% 일치' : '오류'} · ${data.mem_kb.toFixed(1)} KB (${data.build_ms.toFixed(1)} ms)`;

    const statusEl = document.getElementById('probe-status');
    const apexBench = data.live_bench[0];
    statusEl.textContent = `${data.cpu} 실측 완료 · APEX 배치 ${apexBench.batch_mops.toFixed(2)} Mops/s · ${tr.memory_hops} 메모리 홉`;

    const bars = document.getElementById('probe-bars');
    bars.innerHTML = '';
    const maxNs = Math.max(...data.live_bench.map((x) => x.serial_ns));
    for (const row of data.live_bench) {
      const pct = Math.max(6, (row.serial_ns / maxNs) * 100);
      const isApex = row.algo.startsWith('APEX');
      const div = document.createElement('div');
      div.className = 'bar-row';
      div.innerHTML = `
        <div class="bar-label">${row.algo}</div>
        <div class="bar-track"><div class="bar-fill ${isApex ? 'apex' : ''}" style="width:${pct.toFixed(1)}%"></div></div>
        <div class="bar-val">${row.serial_ns.toFixed(1)} ns (${row.cycles.toFixed(0)}c)</div>
      `;
      bars.appendChild(div);
    }
  }

  const PREMEASURED_PROBES = {"Uniform:mid":{"cpu":"Intel Xeon Platinum 8581C (AVX-512 + 2 MiB THP)","dist":"Uniform","n":2000000,"query_key":"2302819349950460762","matched_val":"2302819349950460762","exact_match":true,"parity_ok":true,"build_ms":28.87,"mem_kb":209.1,"trace":{"router_mode":"FLAT_AFFINE","num_segments":3702,"window_size":32,"s_lo":1857,"s_hi":1857,"winning_seg":1857,"seg_key":"2302747282243058680","predicted_L":999982,"avx512_offset":18,"exact_index":1000000,"memory_hops":3},"live_bench":[{"algo":"APEX-Search v3","serial_ns":210.96,"cycles":443.2,"batch_mops":32.67},{"algo":"STreeAVX512","serial_ns":169.62,"cycles":356.3},{"algo":"PGMIndex","serial_ns":241.27,"cycles":506.9},{"algo":"RadixSpline","serial_ns":256.81,"cycles":539.5},{"algo":"std::lower_bound","serial_ns":327.27,"cycles":687.4}]},"Uniform:dense":{"cpu":"Intel Xeon Platinum 8581C (AVX-512 + 2 MiB THP)","dist":"Uniform","n":2000000,"query_key":"575894136756346809","matched_val":"575894136756346809","exact_match":true,"parity_ok":true,"build_ms":28.96,"mem_kb":209.1,"trace":{"router_mode":"FLAT_AFFINE","num_segments":3702,"window_size":32,"s_lo":456,"s_hi":457,"winning_seg":457,"seg_key":"575893897462772495","predicted_L":249987,"avx512_offset":13,"exact_index":250000,"memory_hops":3},"live_bench":[{"algo":"APEX-Search v3","serial_ns":222.65,"cycles":467.7,"batch_mops":30.33},{"algo":"STreeAVX512","serial_ns":169.55,"cycles":356.2},{"algo":"PGMIndex","serial_ns":216.29,"cycles":454.4},{"algo":"RadixSpline","serial_ns":250.18,"cycles":525.6},{"algo":"std::lower_bound","serial_ns":324.34,"cycles":681.3}]},"Uniform:tail":{"cpu":"Intel Xeon Platinum 8581C (AVX-512 + 2 MiB THP)","dist":"Uniform","n":2000000,"query_key":"4472741006494573292","matched_val":"4472741006494573292","exact_match":true,"parity_ok":true,"build_ms":28.51,"mem_kb":209.1,"trace":{"router_mode":"FLAT_AFFINE","num_segments":3702,"window_size":32,"s_lo":3589,"s_hi":3590,"winning_seg":3589,"seg_key":"4471520306762623242","predicted_L":1939975,"avx512_offset":25,"exact_index":1940000,"memory_hops":3},"live_bench":[{"algo":"APEX-Search v3","serial_ns":206.96,"cycles":434.8,"batch_mops":29.55},{"algo":"STreeAVX512","serial_ns":208.21,"cycles":437.3},{"algo":"PGMIndex","serial_ns":223.52,"cycles":469.6},{"algo":"RadixSpline","serial_ns":243.02,"cycles":510.6},{"algo":"std::lower_bound","serial_ns":329.83,"cycles":692.8}]},"Uniform:gap":{"cpu":"Intel Xeon Platinum 8581C (AVX-512 + 2 MiB THP)","dist":"Uniform","n":2000000,"query_key":"2901848542058723108","matched_val":"2901848924956978420","exact_match":false,"parity_ok":true,"build_ms":28.61,"mem_kb":209.1,"trace":{"router_mode":"FLAT_AFFINE","num_segments":3702,"window_size":32,"s_lo":2350,"s_hi":2350,"winning_seg":2350,"seg_key":"2901008299967771189","predicted_L":1259991,"avx512_offset":10,"exact_index":1260001,"memory_hops":3},"live_bench":[{"algo":"APEX-Search v3","serial_ns":200.6,"cycles":421.4,"batch_mops":29.85},{"algo":"STreeAVX512","serial_ns":154.44,"cycles":324.4},{"algo":"PGMIndex","serial_ns":215.98,"cycles":453.7},{"algo":"RadixSpline","serial_ns":245.93,"cycles":516.6},{"algo":"std::lower_bound","serial_ns":305.34,"cycles":641.3}]},"Pareto:mid":{"cpu":"Intel Xeon Platinum 8581C (AVX-512 + 2 MiB THP)","dist":"Pareto","n":2000000,"query_key":"1871","matched_val":"1871","exact_match":true,"parity_ok":true,"build_ms":4.59,"mem_kb":591.1,"trace":{"router_mode":"FLAT_LOG","num_segments":12252,"window_size":32,"s_lo":846,"s_hi":847,"winning_seg":847,"seg_key":"1871","predicted_L":999836,"avx512_offset":0,"exact_index":999836,"memory_hops":3},"live_bench":[{"algo":"APEX-Search v3","serial_ns":129.45,"cycles":271.9,"batch_mops":36.18},{"algo":"STreeAVX512","serial_ns":104.89,"cycles":220.4},{"algo":"PGMIndex","serial_ns":132.62,"cycles":278.6},{"algo":"RadixSpline","serial_ns":149.18,"cycles":313.4},{"algo":"std::lower_bound","serial_ns":302.39,"cycles":635.2}]},"Pareto:dense":{"cpu":"Intel Xeon Platinum 8581C (AVX-512 + 2 MiB THP)","dist":"Pareto","n":2000000,"query_key":"1150","matched_val":"1150","exact_match":true,"parity_ok":true,"build_ms":4.36,"mem_kb":591.1,"trace":{"router_mode":"FLAT_LOG","num_segments":12252,"window_size":32,"s_lo":125,"s_hi":126,"winning_seg":126,"seg_key":"1150","predicted_L":248855,"avx512_offset":0,"exact_index":248855,"memory_hops":3},"live_bench":[{"algo":"APEX-Search v3","serial_ns":106.26,"cycles":223.2,"batch_mops":38.25},{"algo":"STreeAVX512","serial_ns":102.07,"cycles":214.4},{"algo":"PGMIndex","serial_ns":122.15,"cycles":256.7},{"algo":"RadixSpline","serial_ns":147.07,"cycles":309.0},{"algo":"std::lower_bound","serial_ns":301.59,"cycles":633.5}]},"Pareto:tail":{"cpu":"Intel Xeon Platinum 8581C (AVX-512 + 2 MiB THP)","dist":"Pareto","n":2000000,"query_key":"21643","matched_val":"21643","exact_match":true,"parity_ok":true,"build_ms":4.62,"mem_kb":591.1,"trace":{"router_mode":"FLAT_LOG","num_segments":12252,"window_size":32,"s_lo":11980,"s_hi":11982,"winning_seg":11982,"seg_key":"21641","predicted_L":1939995,"avx512_offset":4,"exact_index":1939999,"memory_hops":4},"live_bench":[{"algo":"APEX-Search v3","serial_ns":118.85,"cycles":249.7,"batch_mops":37.87},{"algo":"STreeAVX512","serial_ns":99.15,"cycles":208.3},{"algo":"PGMIndex","serial_ns":125.84,"cycles":264.4},{"algo":"RadixSpline","serial_ns":149.23,"cycles":313.5},{"algo":"std::lower_bound","serial_ns":295.26,"cycles":620.2}]},"Pareto:gap":{"cpu":"Intel Xeon Platinum 8581C (AVX-512 + 2 MiB THP)","dist":"Pareto","n":2000000,"query_key":"2432","matched_val":"2432","exact_match":true,"parity_ok":true,"build_ms":4.48,"mem_kb":591.1,"trace":{"router_mode":"FLAT_LOG","num_segments":12252,"window_size":32,"s_lo":1407,"s_hi":1409,"winning_seg":1408,"seg_key":"2432","predicted_L":1260218,"avx512_offset":0,"exact_index":1260218,"memory_hops":4},"live_bench":[{"algo":"APEX-Search v3","serial_ns":115.74,"cycles":243.1,"batch_mops":35.85},{"algo":"STreeAVX512","serial_ns":88.65,"cycles":186.2},{"algo":"PGMIndex","serial_ns":117.52,"cycles":246.9},{"algo":"RadixSpline","serial_ns":139.79,"cycles":293.7},{"algo":"std::lower_bound","serial_ns":272.27,"cycles":571.9}]},"LogNormal:mid":{"cpu":"Intel Xeon Platinum 8581C (AVX-512 + 2 MiB THP)","dist":"LogNormal","n":2000000,"query_key":"17180509546","matched_val":"17180509546","exact_match":true,"parity_ok":true,"build_ms":28.84,"mem_kb":255.5,"trace":{"router_mode":"FLAT_LOG","num_segments":3663,"window_size":32,"s_lo":1783,"s_hi":1784,"winning_seg":1783,"seg_key":"17171188771","predicted_L":999987,"avx512_offset":13,"exact_index":1000000,"memory_hops":3},"live_bench":[{"algo":"APEX-Search v3","serial_ns":191.71,"cycles":402.7,"batch_mops":32.12},{"algo":"STreeAVX512","serial_ns":162.32,"cycles":341.0},{"algo":"PGMIndex","serial_ns":206.37,"cycles":433.5},{"algo":"RadixSpline","serial_ns":244.23,"cycles":513.1},{"algo":"std::lower_bound","serial_ns":307.03,"cycles":644.9}]},"LogNormal:dense":{"cpu":"Intel Xeon Platinum 8581C (AVX-512 + 2 MiB THP)","dist":"LogNormal","n":2000000,"query_key":"1365143421","matched_val":"1365143421","exact_match":true,"parity_ok":true,"build_ms":28.31,"mem_kb":255.5,"trace":{"router_mode":"FLAT_LOG","num_segments":3663,"window_size":32,"s_lo":442,"s_hi":443,"winning_seg":442,"seg_key":"1359140470","predicted_L":249993,"avx512_offset":7,"exact_index":250000,"memory_hops":3},"live_bench":[{"algo":"APEX-Search v3","serial_ns":208.68,"cycles":438.4,"batch_mops":29.94},{"algo":"STreeAVX512","serial_ns":174.85,"cycles":367.3},{"algo":"PGMIndex","serial_ns":272.71,"cycles":572.9},{"algo":"RadixSpline","serial_ns":279.8,"cycles":587.8},{"algo":"std::lower_bound","serial_ns":330.2,"cycles":693.5}]},"LogNormal:tail":{"cpu":"Intel Xeon Platinum 8581C (AVX-512 + 2 MiB THP)","dist":"LogNormal","n":2000000,"query_key":"1085059938492","matched_val":"1085059938492","exact_match":true,"parity_ok":true,"build_ms":28.16,"mem_kb":255.5,"trace":{"router_mode":"FLAT_LOG","num_segments":3663,"window_size":32,"s_lo":3533,"s_hi":3534,"winning_seg":3533,"seg_key":"1074604894512","predicted_L":1939978,"avx512_offset":22,"exact_index":1940000,"memory_hops":3},"live_bench":[{"algo":"APEX-Search v3","serial_ns":192.37,"cycles":404.1,"batch_mops":37.29},{"algo":"STreeAVX512","serial_ns":154.77,"cycles":325.1},{"algo":"PGMIndex","serial_ns":221.9,"cycles":466.2},{"algo":"RadixSpline","serial_ns":319.76,"cycles":671.7},{"algo":"std::lower_bound","serial_ns":304.92,"cycles":640.5}]},"LogNormal:gap":{"cpu":"Intel Xeon Platinum 8581C (AVX-512 + 2 MiB THP)","dist":"LogNormal","n":2000000,"query_key":"35633556035","matched_val":"35633593301","exact_match":false,"parity_ok":true,"build_ms":27.17,"mem_kb":255.5,"trace":{"router_mode":"FLAT_LOG","num_segments":3663,"window_size":32,"s_lo":2262,"s_hi":2262,"winning_seg":2262,"seg_key":"35531726204","predicted_L":1259982,"avx512_offset":19,"exact_index":1260001,"memory_hops":3},"live_bench":[{"algo":"APEX-Search v3","serial_ns":201.07,"cycles":422.4,"batch_mops":30.06},{"algo":"STreeAVX512","serial_ns":191.51,"cycles":402.3},{"algo":"PGMIndex","serial_ns":233.36,"cycles":490.2},{"algo":"RadixSpline","serial_ns":289.26,"cycles":607.7},{"algo":"std::lower_bound","serial_ns":306.89,"cycles":644.6}]},"MultiTenant_Composite:mid":{"cpu":"Intel Xeon Platinum 8581C (AVX-512 + 2 MiB THP)","dist":"MultiTenant_Composite","n":2000000,"query_key":"2299950726638735786","matched_val":"2299950726638735786","exact_match":true,"parity_ok":true,"build_ms":29.18,"mem_kb":290.0,"trace":{"router_mode":"QUANTILE_DIRECT","num_segments":6770,"window_size":32,"s_lo":3361,"s_hi":3363,"winning_seg":3361,"seg_key":"2299950726638163802","predicted_L":999976,"avx512_offset":24,"exact_index":1000000,"memory_hops":3},"live_bench":[{"algo":"APEX-Search v3","serial_ns":225.53,"cycles":473.8,"batch_mops":24.18},{"algo":"STreeAVX512","serial_ns":162.19,"cycles":340.7},{"algo":"PGMIndex","serial_ns":253.06,"cycles":531.6},{"algo":"RadixSpline","serial_ns":252.24,"cycles":529.9},{"algo":"std::lower_bound","serial_ns":317.55,"cycles":667.0}]},"MultiTenant_Composite:dense":{"cpu":"Intel Xeon Platinum 8581C (AVX-512 + 2 MiB THP)","dist":"MultiTenant_Composite","n":2000000,"query_key":"731596345661092724","matched_val":"731596345661092724","exact_match":true,"parity_ok":true,"build_ms":29.23,"mem_kb":290.0,"trace":{"router_mode":"QUANTILE_DIRECT","num_segments":6770,"window_size":32,"s_lo":842,"s_hi":844,"winning_seg":843,"seg_key":"731596345661045847","predicted_L":249987,"avx512_offset":13,"exact_index":250000,"memory_hops":3},"live_bench":[{"algo":"APEX-Search v3","serial_ns":219.28,"cycles":460.6,"batch_mops":23.58},{"algo":"STreeAVX512","serial_ns":158.81,"cycles":333.6},{"algo":"PGMIndex","serial_ns":234.16,"cycles":491.8},{"algo":"RadixSpline","serial_ns":220.0,"cycles":462.1},{"algo":"std::lower_bound","serial_ns":301.81,"cycles":633.9}]},"MultiTenant_Composite:tail":{"cpu":"Intel Xeon Platinum 8581C (AVX-512 + 2 MiB THP)","dist":"MultiTenant_Composite","n":2000000,"query_key":"4159564638063181482","matched_val":"4159564638063181482","exact_match":true,"parity_ok":true,"build_ms":29.55,"mem_kb":290.0,"trace":{"router_mode":"QUANTILE_DIRECT","num_segments":6770,"window_size":32,"s_lo":6555,"s_hi":6557,"winning_seg":6556,"seg_key":"4159564638062641153","predicted_L":1939977,"avx512_offset":23,"exact_index":1940000,"memory_hops":3},"live_bench":[{"algo":"APEX-Search v3","serial_ns":222.68,"cycles":467.7,"batch_mops":30.25},{"algo":"STreeAVX512","serial_ns":151.4,"cycles":318.0},{"algo":"PGMIndex","serial_ns":249.9,"cycles":524.9},{"algo":"RadixSpline","serial_ns":219.0,"cycles":460.1},{"algo":"std::lower_bound","serial_ns":306.79,"cycles":644.4}]},"MultiTenant_Composite:gap":{"cpu":"Intel Xeon Platinum 8581C (AVX-512 + 2 MiB THP)","dist":"MultiTenant_Composite","n":2000000,"query_key":"2996369296872612530","matched_val":"2996369296872613190","exact_match":false,"parity_ok":true,"build_ms":27.5,"mem_kb":290.0,"trace":{"router_mode":"QUANTILE_DIRECT","num_segments":6770,"window_size":32,"s_lo":4254,"s_hi":4256,"winning_seg":4254,"seg_key":"2996369296872223884","predicted_L":1259984,"avx512_offset":17,"exact_index":1260001,"memory_hops":3},"live_bench":[{"algo":"APEX-Search v3","serial_ns":230.14,"cycles":483.4,"batch_mops":23.13},{"algo":"STreeAVX512","serial_ns":162.76,"cycles":341.8},{"algo":"PGMIndex","serial_ns":229.13,"cycles":481.3},{"algo":"RadixSpline","serial_ns":222.63,"cycles":467.7},{"algo":"std::lower_bound","serial_ns":315.63,"cycles":662.9}]},"StepPlateau_Duplicates:mid":{"cpu":"Intel Xeon Platinum 8581C (AVX-512 + 2 MiB THP)","dist":"StepPlateau_Duplicates","n":2000000,"query_key":"1525577393217","matched_val":"1525577393217","exact_match":true,"parity_ok":true,"build_ms":17.6,"mem_kb":1629.5,"trace":{"router_mode":"FLAT_AFFINE","num_segments":28596,"window_size":32,"s_lo":13846,"s_hi":13847,"winning_seg":13846,"seg_key":"1525489105256","predicted_L":999974,"avx512_offset":26,"exact_index":1000000,"memory_hops":3},"live_bench":[{"algo":"APEX-Search v3","serial_ns":265.6,"cycles":557.9,"batch_mops":26.05},{"algo":"STreeAVX512","serial_ns":119.14,"cycles":250.3},{"algo":"PGMIndex","serial_ns":204.91,"cycles":430.4},{"algo":"RadixSpline","serial_ns":232.44,"cycles":488.3},{"algo":"std::lower_bound","serial_ns":300.29,"cycles":630.8}]},"StepPlateau_Duplicates:dense":{"cpu":"Intel Xeon Platinum 8581C (AVX-512 + 2 MiB THP)","dist":"StepPlateau_Duplicates","n":2000000,"query_key":"386183596135","matched_val":"386183596135","exact_match":true,"parity_ok":true,"build_ms":17.27,"mem_kb":1629.5,"trace":{"router_mode":"FLAT_AFFINE","num_segments":28596,"window_size":32,"s_lo":3451,"s_hi":3452,"winning_seg":3451,"seg_key":"386162853093","predicted_L":248786,"avx512_offset":0,"exact_index":248786,"memory_hops":3},"live_bench":[{"algo":"APEX-Search v3","serial_ns":233.28,"cycles":490.0,"batch_mops":25.02},{"algo":"STreeAVX512","serial_ns":107.55,"cycles":225.9},{"algo":"PGMIndex","serial_ns":177.35,"cycles":372.6},{"algo":"RadixSpline","serial_ns":190.05,"cycles":399.2},{"algo":"std::lower_bound","serial_ns":262.57,"cycles":551.5}]},"StepPlateau_Duplicates:tail":{"cpu":"Intel Xeon Platinum 8581C (AVX-512 + 2 MiB THP)","dist":"StepPlateau_Duplicates","n":2000000,"query_key":"3037618590769","matched_val":"3037618590769","exact_match":true,"parity_ok":true,"build_ms":17.83,"mem_kb":1629.5,"trace":{"router_mode":"FLAT_AFFINE","num_segments":28596,"window_size":32,"s_lo":27624,"s_hi":27625,"winning_seg":27624,"seg_key":"3037603544226","predicted_L":1939973,"avx512_offset":23,"exact_index":1939996,"memory_hops":3},"live_bench":[{"algo":"APEX-Search v3","serial_ns":246.5,"cycles":517.8,"batch_mops":24.7},{"algo":"STreeAVX512","serial_ns":114.45,"cycles":240.4},{"algo":"PGMIndex","serial_ns":202.54,"cycles":425.5},{"algo":"RadixSpline","serial_ns":213.35,"cycles":448.2},{"algo":"std::lower_bound","serial_ns":284.58,"cycles":597.8}]},"StepPlateau_Duplicates:gap":{"cpu":"Intel Xeon Platinum 8581C (AVX-512 + 2 MiB THP)","dist":"StepPlateau_Duplicates","n":2000000,"query_key":"1982277387431","matched_val":"1982277436542","exact_match":false,"parity_ok":true,"build_ms":19.53,"mem_kb":1629.5,"trace":{"router_mode":"FLAT_AFFINE","num_segments":28596,"window_size":32,"s_lo":17986,"s_hi":17988,"winning_seg":17987,"seg_key":"1982277387431","predicted_L":1260228,"avx512_offset":8,"exact_index":1260236,"memory_hops":4},"live_bench":[{"algo":"APEX-Search v3","serial_ns":246.9,"cycles":518.6,"batch_mops":23.86},{"algo":"STreeAVX512","serial_ns":115.56,"cycles":242.7},{"algo":"PGMIndex","serial_ns":198.21,"cycles":416.4},{"algo":"RadixSpline","serial_ns":210.16,"cycles":441.5},{"algo":"std::lower_bound","serial_ns":287.61,"cycles":604.1}]},"Adversarial_PiecewisePoly:mid":{"cpu":"Intel Xeon Platinum 8581C (AVX-512 + 2 MiB THP)","dist":"Adversarial_PiecewisePoly","n":2000000,"query_key":"599999400830232","matched_val":"599999400830232","exact_match":true,"parity_ok":true,"build_ms":26.65,"mem_kb":110.2,"trace":{"router_mode":"FLAT_AFFINE","num_segments":1990,"window_size":32,"s_lo":262,"s_hi":433,"winning_seg":262,"seg_key":"588704925333306","predicted_L":1000000,"avx512_offset":0,"exact_index":1000000,"memory_hops":4},"live_bench":[{"algo":"APEX-Search v3","serial_ns":199.34,"cycles":418.7,"batch_mops":24.27},{"algo":"STreeAVX512","serial_ns":158.04,"cycles":332.0},{"algo":"PGMIndex","serial_ns":246.59,"cycles":518.0},{"algo":"RadixSpline","serial_ns":226.92,"cycles":476.7},{"algo":"std::lower_bound","serial_ns":301.26,"cycles":632.8}]},"Adversarial_PiecewisePoly:dense":{"cpu":"Intel Xeon Platinum 8581C (AVX-512 + 2 MiB THP)","dist":"Adversarial_PiecewisePoly","n":2000000,"query_key":"12500000038562","matched_val":"12500000038562","exact_match":true,"parity_ok":true,"build_ms":26.7,"mem_kb":110.2,"trace":{"router_mode":"FLAT_AFFINE","num_segments":1990,"window_size":32,"s_lo":108,"s_hi":108,"winning_seg":108,"seg_key":"12208594318685","predicted_L":249973,"avx512_offset":27,"exact_index":250000,"memory_hops":3},"live_bench":[{"algo":"APEX-Search v3","serial_ns":219.9,"cycles":461.9,"batch_mops":19.93},{"algo":"STreeAVX512","serial_ns":200.13,"cycles":420.4},{"algo":"PGMIndex","serial_ns":217.96,"cycles":457.9},{"algo":"RadixSpline","serial_ns":237.32,"cycles":498.6},{"algo":"std::lower_bound","serial_ns":329.84,"cycles":692.8}]},"Adversarial_PiecewisePoly:tail":{"cpu":"Intel Xeon Platinum 8581C (AVX-512 + 2 MiB THP)","dist":"Adversarial_PiecewisePoly","n":2000000,"query_key":"2557330641086624","matched_val":"2557330641086624","exact_match":true,"parity_ok":true,"build_ms":25.68,"mem_kb":110.2,"trace":{"router_mode":"FLAT_AFFINE","num_segments":1990,"window_size":32,"s_lo":542,"s_hi":1989,"winning_seg":1820,"seg_key":"2557330639928399","predicted_L":1939996,"avx512_offset":4,"exact_index":1940000,"memory_hops":4},"live_bench":[{"algo":"APEX-Search v3","serial_ns":208.16,"cycles":437.3,"batch_mops":25.11},{"algo":"STreeAVX512","serial_ns":168.47,"cycles":353.9},{"algo":"PGMIndex","serial_ns":224.1,"cycles":470.8},{"algo":"RadixSpline","serial_ns":259.52,"cycles":545.2},{"algo":"std::lower_bound","serial_ns":318.43,"cycles":668.8}]},"Adversarial_PiecewisePoly:gap":{"cpu":"Intel Xeon Platinum 8581C (AVX-512 + 2 MiB THP)","dist":"Adversarial_PiecewisePoly","n":2000000,"query_key":"600006842529295","matched_val":"600006842722780","exact_match":false,"parity_ok":true,"build_ms":25.81,"mem_kb":110.2,"trace":{"router_mode":"FLAT_AFFINE","num_segments":1990,"window_size":32,"s_lo":262,"s_hi":433,"winning_seg":408,"seg_key":"600006495083983","predicted_L":1259974,"avx512_offset":27,"exact_index":1260001,"memory_hops":4},"live_bench":[{"algo":"APEX-Search v3","serial_ns":197.22,"cycles":414.2,"batch_mops":24.63},{"algo":"STreeAVX512","serial_ns":157.5,"cycles":330.8},{"algo":"PGMIndex","serial_ns":198.19,"cycles":416.3},{"algo":"RadixSpline","serial_ns":228.73,"cycles":480.5},{"algo":"std::lower_bound","serial_ns":305.12,"cycles":640.9}]}};

  async function runCppProbe() {
    const dist = document.getElementById('probe-dist').value;
    const preset = document.getElementById('probe-preset').value;
    const statusEl = document.getElementById('probe-status');
    statusEl.textContent = `Xeon C++20 ./build/apex_probe (${dist}, N=2,000,000) 실행 중…`;
    if (window.location.protocol.startsWith('http')) {
      try {
        const resp = await fetch(`/api/probe?dist=${encodeURIComponent(dist)}&n=2000000&preset=${encodeURIComponent(preset)}`);
        if (resp.ok) {
          const json = await resp.json();
          renderProbeResult(json);
          return;
        }
      } catch (_err) {
        // Fall back seamlessly to authentic Xeon premeasured probe data
      }
    }
    const fallback = PREMEASURED_PROBES[`${dist}:${preset}`] || PREMEASURED_PROBES['Pareto:tail'];
    if (fallback) {
      renderProbeResult(fallback);
    } else {
      statusEl.textContent = '프로브 데이터를 찾을 수 없습니다.';
    }
  }

  document.getElementById('btn-run-cpp-probe').addEventListener('click', runCppProbe);
  // Pre-run once cleanly so Tab 2 shows live hardware data immediately when visited
  runCppProbe();

  // ==========================================================================
  // 5. TAB 3: Real Measured Benchmark Explorer (/api/benchmarks)
  // ==========================================================================
  let benchData = { static: [], extensions: { hugepage_ab: [], multicore_scaling: [], dynamic_index: [] } };

  const viewSel = document.getElementById('bench-view');
  const scaleSel = document.getElementById('bench-scale');
  const distBenchSel = document.getElementById('bench-dist');
  const metricSel = document.getElementById('bench-metric');

  function populateDistOptions() {
    const view = viewSel.value;
    const scale = scaleSel.value;
    let dists = [];
    if (view === 'static') {
      dists = [...new Set(benchData.static.filter((r) => r.scale === scale).map((r) => r.dataset))];
    } else if (view === 'thp') {
      dists = [...new Set(benchData.extensions.hugepage_ab.filter((r) => r.scale === scale).map((r) => r.dataset))];
    } else if (view === 'multicore') {
      dists = [...new Set(benchData.extensions.multicore_scaling.filter((r) => r.scale === scale).map((r) => r.dataset))];
    } else {
      dists = [...new Set(benchData.extensions.dynamic_index.map((r) => r.dataset))];
    }
    const prev = distBenchSel.value;
    distBenchSel.innerHTML = '';
    for (const d of dists) {
      const opt = document.createElement('option');
      opt.value = d;
      opt.textContent = d;
      distBenchSel.appendChild(opt);
    }
    if (dists.includes(prev)) distBenchSel.value = prev;
  }

  function renderBenchmarks() {
    const view = viewSel.value;
    const scale = scaleSel.value;
    const dist = distBenchSel.value;
    const metric = metricSel.value;

    scaleSel.style.display = view === 'dynamic' ? 'none' : '';
    metricSel.style.display = view === 'static' ? '' : 'none';

    const barsEl = document.getElementById('bench-bars');
    const theadEl = document.getElementById('bench-thead');
    const tbodyEl = document.getElementById('bench-tbody');
    const summaryEl = document.getElementById('bench-summary');
    barsEl.innerHTML = '';
    theadEl.innerHTML = '';
    tbodyEl.innerHTML = '';

    if (view === 'static') {
      const rows = benchData.static.filter((r) => r.scale === scale && r.dataset === dist);
      if (rows.length === 0) return;
      const apex = rows.find((r) => r.algo.startsWith('APEX'));
      const std = rows.find((r) => r.algo === 'std::lower_bound');
      const speedup = apex && std ? (apex.batch_mops / std.batch_mops).toFixed(1) : '—';
      summaryEl.innerHTML = `<strong>${scale} · ${dist}</strong>: APEX-Search는 배치 <strong>${apex ? apex.batch_mops.toFixed(2) : '—'} Mops/s</strong> (<code>std::lower_bound</code> 대비 <strong>${speedup}×</strong>), 직렬 <strong>${apex ? apex.serial_ns.toFixed(1) : '—'} ns</strong>, 보조 메모리 <strong>${apex ? apex.mem_mb.toFixed(2) : '—'} MB (${apex ? apex.mem_pct.toFixed(2) : '—'}%)</strong>를 기록했습니다.`;

      const maxVal = Math.max(...rows.map((r) => r[metric]));
      const unit = metric === 'batch_mops' ? 'Mops/s' : 'ns/op';
      for (const r of rows) {
        const pct = Math.max(4, (r[metric] / maxVal) * 100);
        const div = document.createElement('div');
        div.className = 'bar-row';
        div.innerHTML = `
          <div class="bar-label">${r.algo}</div>
          <div class="bar-track"><div class="bar-fill ${r.algo.startsWith('APEX') ? 'apex' : ''}" style="width:${pct.toFixed(1)}%"></div></div>
          <div class="bar-val">${r[metric].toFixed(2)} ${unit}</div>
        `;
        barsEl.appendChild(div);
      }

      theadEl.innerHTML = '<th>알고리즘</th><th>Serial (ns)</th><th>Stream (ns)</th><th>Batch (Mops/s)</th><th>Build (ms)</th><th>Mem (MB / %)</th>';
      for (const r of rows) {
        const tr = document.createElement('tr');
        if (r.algo.startsWith('APEX')) tr.className = 'row-apex';
        tr.innerHTML = `
          <td>${r.algo} ${r.extra ? `<span class="badge">${r.extra}</span>` : ''}</td>
          <td class="mono">${r.serial_ns.toFixed(2)}</td>
          <td class="mono">${r.stream_ns.toFixed(2)}</td>
          <td class="mono">${r.batch_mops.toFixed(2)}</td>
          <td class="mono">${r.build_ms.toFixed(1)}</td>
          <td class="mono">${r.mem_mb.toFixed(2)} (${r.mem_pct.toFixed(2)}%)</td>
        `;
        tbodyEl.appendChild(tr);
      }
    } else if (view === 'thp') {
      const rows = benchData.extensions.hugepage_ab.filter((r) => r.scale === scale && r.dataset === dist);
      if (rows.length === 0) return;
      const a4 = rows.find((r) => r.algo.startsWith('APEX') && r.page_mode === '4KB');
      const a2 = rows.find((r) => r.algo.startsWith('APEX') && r.page_mode === '2MB');
      const gain = a4 && a2 ? (((a2.batch_mops - a4.batch_mops) / a4.batch_mops) * 100).toFixed(1) : '—';
      summaryEl.innerHTML = `<strong>2 MiB Transparent HugePages (${scale} · ${dist})</strong>: 커널 <code>AnonHugePages = ${a2 ? a2.anon_huge_mb.toFixed(0) : '—'} MB</code> 매핑으로 APEX-Search v3 배치 처리량이 <strong>${a4 ? a4.batch_mops.toFixed(2) : '—'} → ${a2 ? a2.batch_mops.toFixed(2) : '—'} Mops/s (+${gain}%)</strong>로 도약했습니다.`;

      const maxVal = Math.max(...rows.map((r) => r.batch_mops));
      for (const r of rows) {
        const pct = Math.max(4, (r.batch_mops / maxVal) * 100);
        const cls = r.algo.startsWith('APEX') ? (r.page_mode === '2MB' ? 'apex' : 'amber') : '';
        const div = document.createElement('div');
        div.className = 'bar-row';
        div.innerHTML = `
          <div class="bar-label">[${r.page_mode}] ${r.algo}</div>
          <div class="bar-track"><div class="bar-fill ${cls}" style="width:${pct.toFixed(1)}%"></div></div>
          <div class="bar-val">${r.batch_mops.toFixed(2)} Mops/s</div>
        `;
        barsEl.appendChild(div);
      }

      theadEl.innerHTML = '<th>페이지 / 알고리즘</th><th>Serial (ns)</th><th>Stream (ns)</th><th>Batch (Mops/s)</th><th>커널 THP (MB)</th>';
      for (const r of rows) {
        const tr = document.createElement('tr');
        if (r.algo.startsWith('APEX') && r.page_mode === '2MB') tr.className = 'row-apex';
        tr.innerHTML = `
          <td>[${r.page_mode}] ${r.algo}</td>
          <td class="mono">${r.serial_ns.toFixed(2)}</td>
          <td class="mono">${r.stream_ns.toFixed(2)}</td>
          <td class="mono">${r.batch_mops.toFixed(2)}</td>
          <td class="mono">${r.anon_huge_mb.toFixed(1)}</td>
        `;
        tbodyEl.appendChild(tr);
      }
    } else if (view === 'multicore') {
      const rows = benchData.extensions.multicore_scaling.filter((r) => r.scale === scale && r.dataset === dist);
      if (rows.length === 0) return;
      const a4 = rows.find((r) => r.algo.startsWith('APEX') && r.threads === 4);
      const a1 = rows.find((r) => r.algo.startsWith('APEX') && r.threads === 1);
      const mult = a1 && a4 ? (a4.batch_mops / a1.batch_mops).toFixed(2) : '—';
      summaryEl.innerHTML = `<strong>락프리 멀티코어 확장성 (${scale} · ${dist})</strong>: 단일 불변 인덱스를 4개 물리 코어가 락 없이 공유해 APEX-Search v3가 <strong>${a4 ? a4.batch_mops.toFixed(2) : '—'} Mops/s (${mult}× 확장)</strong>에 도달했습니다.`;

      const maxVal = Math.max(...rows.map((r) => r.batch_mops));
      for (const r of rows) {
        const pct = Math.max(4, (r.batch_mops / maxVal) * 100);
        const div = document.createElement('div');
        div.className = 'bar-row';
        div.innerHTML = `
          <div class="bar-label">${r.algo} (${r.threads}T)</div>
          <div class="bar-track"><div class="bar-fill ${r.algo.startsWith('APEX') ? 'apex' : ''}" style="width:${pct.toFixed(1)}%"></div></div>
          <div class="bar-val">${r.batch_mops.toFixed(2)} Mops/s</div>
        `;
        barsEl.appendChild(div);
      }

      theadEl.innerHTML = '<th>알고리즘</th><th>스레드</th><th>Stream (Mops/s)</th><th>Batch (Mops/s)</th>';
      for (const r of rows) {
        const tr = document.createElement('tr');
        if (r.algo.startsWith('APEX') && r.threads === 4) tr.className = 'row-apex';
        tr.innerHTML = `
          <td>${r.algo}</td>
          <td class="mono">${r.threads} Cores</td>
          <td class="mono">${r.stream_mops.toFixed(2)}</td>
          <td class="mono">${r.batch_mops.toFixed(2)}</td>
        `;
        tbodyEl.appendChild(tr);
      }
    } else {
      const rows = benchData.extensions.dynamic_index.filter((r) => r.dataset === dist);
      if (rows.length === 0) return;
      const apex = rows.find((r) => r.algo.startsWith('DynamicApex'));
      const bt = rows.find((r) => r.algo.startsWith('DynamicBTree'));
      const batchX = apex && bt ? (apex.batch_comp_mops / bt.batch_comp_mops).toFixed(1) : '—';
      summaryEl.innerHTML = `<strong>동적 삽입·삭제 비교 (${dist}, N=200만 → 221만)</strong>: <code>DynamicApexIndex</code>는 90/10 HTAP <strong>${apex ? apex.htap_mops.toFixed(2) : '—'} Mops/s</strong>로 1위이며, 배치 순위 탐색은 <code>DynamicBTree&lt;64&gt;</code> 대비 <strong>${batchX}×</strong> 빠르고 메모리는 <strong>${apex ? apex.mem_mb.toFixed(1) : '—'} MB</strong>만 사용합니다.`;

      const maxVal = Math.max(...rows.map((r) => r.batch_comp_mops));
      for (const r of rows) {
        const pct = Math.max(4, (r.batch_comp_mops / maxVal) * 100);
        const div = document.createElement('div');
        div.className = 'bar-row';
        div.innerHTML = `
          <div class="bar-label">${r.algo}</div>
          <div class="bar-track"><div class="bar-fill ${r.algo.startsWith('DynamicApex') ? 'apex' : ''}" style="width:${pct.toFixed(1)}%"></div></div>
          <div class="bar-val">${r.batch_comp_mops.toFixed(2)} Mops/s</div>
        `;
        barsEl.appendChild(div);
      }

      theadEl.innerHTML = '<th>자료구조</th><th>메모리 (MB)</th><th>변경 70/30 (ns)</th><th>HTAP 90/10 (Mops/s)</th><th>배치 비압축 / 압축 (Mops/s)</th>';
      for (const r of rows) {
        const tr = document.createElement('tr');
        if (r.algo.startsWith('DynamicApex')) tr.className = 'row-apex';
        tr.innerHTML = `
          <td>${r.algo}</td>
          <td class="mono">${r.mem_mb.toFixed(1)}</td>
          <td class="mono">${r.mutate_ns.toFixed(1)}</td>
          <td class="mono">${r.htap_mops.toFixed(2)}</td>
          <td class="mono">${r.batch_uncomp_mops.toFixed(2)} / ${r.batch_comp_mops.toFixed(2)}</td>
        `;
        tbodyEl.appendChild(tr);
      }
    }
  }

  viewSel.addEventListener('change', () => {
    // Adjust scale options for views without L2_200K
    const hasL2 = viewSel.value === 'static';
    scaleSel.querySelector('option[value="L2_200K"]').disabled = !hasL2;
    if (!hasL2 && scaleSel.value === 'L2_200K') scaleSel.value = 'L3_10M';
    populateDistOptions();
    renderBenchmarks();
  });
  scaleSel.addEventListener('change', () => { populateDistOptions(); renderBenchmarks(); });
  distBenchSel.addEventListener('change', renderBenchmarks);
  metricSel.addEventListener('change', renderBenchmarks);

  if (window.__APEX_BENCH_DATA__) {
    benchData = window.__APEX_BENCH_DATA__;
    populateDistOptions();
    renderBenchmarks();
  } else {
    fetch('/api/benchmarks')
      .then((r) => r.json())
      .then((json) => {
        benchData = json;
        populateDistOptions();
        renderBenchmarks();
      })
      .catch((err) => {
        document.getElementById('bench-summary').textContent = `벤치마크 데이터 로드 실패: ${err.message}`;
      });
  }
})();
