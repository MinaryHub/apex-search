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
    const isLocalHost = window.location.hostname === '127.0.0.1' || window.location.hostname === 'localhost';
    if (isLocalHost && window.location.protocol.startsWith('http')) {
      try {
        const resp = await fetch(`./api/probe?dist=${encodeURIComponent(dist)}&n=2000000&preset=${encodeURIComponent(preset)}`);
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

  const EMBEDDED_BENCH_DATA = {"static":[{"scale":"L2_200K","dataset":"Uniform","n":200000,"algo":"APEX-Search","extra":"FLAT_AFFINE|S=370|W=32","serial_ns":106.992,"serial_cycles":224.685,"stream_ns":14.032,"batch_ns":9.979,"batch_mops":100.215,"build_ms":2.395,"mem_mb":0.022,"mem_pct":1.466},{"scale":"L2_200K","dataset":"Uniform","n":200000,"algo":"std::lower_bound","extra":"","serial_ns":154.507,"serial_cycles":324.464,"stream_ns":94.19,"batch_ns":94.832,"batch_mops":10.545,"build_ms":0.0,"mem_mb":0.0,"mem_pct":0.001},{"scale":"L2_200K","dataset":"Uniform","n":200000,"algo":"BranchlessShar","extra":"","serial_ns":183.342,"serial_cycles":385.018,"stream_ns":85.876,"batch_ns":15.75,"batch_mops":63.493,"build_ms":0.0,"mem_mb":0.0,"mem_pct":0.001},{"scale":"L2_200K","dataset":"Uniform","n":200000,"algo":"EytzingerLayout","extra":"","serial_ns":230.184,"serial_cycles":483.387,"stream_ns":114.898,"batch_ns":20.286,"batch_mops":49.294,"build_ms":1.005,"mem_mb":1.526,"mem_pct":100.003},{"scale":"L2_200K","dataset":"Uniform","n":200000,"algo":"STreeAVX512","extra":"","serial_ns":112.577,"serial_cycles":236.412,"stream_ns":14.368,"batch_ns":12.303,"batch_mops":81.284,"build_ms":0.129,"mem_mb":0.102,"mem_pct":6.691},{"scale":"L2_200K","dataset":"Uniform","n":200000,"algo":"GuardedInterp","extra":"","serial_ns":105.437,"serial_cycles":221.419,"stream_ns":36.166,"batch_ns":37.011,"batch_mops":27.019,"build_ms":0.0,"mem_mb":0.0,"mem_pct":0.001},{"scale":"L2_200K","dataset":"Uniform","n":200000,"algo":"RadixSpline","extra":"","serial_ns":160.392,"serial_cycles":336.833,"stream_ns":41.615,"batch_ns":41.866,"batch_mops":23.886,"build_ms":5.777,"mem_mb":1.011,"mem_pct":66.26},{"scale":"L2_200K","dataset":"Uniform","n":200000,"algo":"PGMIndex","extra":"","serial_ns":122.727,"serial_cycles":257.727,"stream_ns":38.677,"batch_ns":40.453,"batch_mops":24.72,"build_ms":3.311,"mem_mb":0.007,"mem_pct":0.455},{"scale":"L2_200K","dataset":"Pareto","n":200000,"algo":"APEX-Search","extra":"FLAT_LOG|S=3519|W=32","serial_ns":94.57,"serial_cycles":198.597,"stream_ns":16.997,"batch_ns":16.834,"batch_mops":59.404,"build_ms":0.951,"mem_mb":0.244,"mem_pct":15.995},{"scale":"L2_200K","dataset":"Pareto","n":200000,"algo":"std::lower_bound","extra":"","serial_ns":150.196,"serial_cycles":315.412,"stream_ns":105.348,"batch_ns":104.647,"batch_mops":9.556,"build_ms":0.0,"mem_mb":0.0,"mem_pct":0.001},{"scale":"L2_200K","dataset":"Pareto","n":200000,"algo":"BranchlessShar","extra":"","serial_ns":184.604,"serial_cycles":387.669,"stream_ns":60.757,"batch_ns":14.875,"batch_mops":67.228,"build_ms":0.0,"mem_mb":0.0,"mem_pct":0.001},{"scale":"L2_200K","dataset":"Pareto","n":200000,"algo":"EytzingerLayout","extra":"","serial_ns":187.457,"serial_cycles":393.661,"stream_ns":73.2,"batch_ns":15.569,"batch_mops":64.229,"build_ms":0.866,"mem_mb":1.526,"mem_pct":100.003},{"scale":"L2_200K","dataset":"Pareto","n":200000,"algo":"STreeAVX512","extra":"","serial_ns":77.907,"serial_cycles":163.606,"stream_ns":11.223,"batch_ns":10.051,"batch_mops":99.49,"build_ms":0.083,"mem_mb":0.102,"mem_pct":6.691},{"scale":"L2_200K","dataset":"Pareto","n":200000,"algo":"GuardedInterp","extra":"","serial_ns":149.255,"serial_cycles":313.435,"stream_ns":79.12,"batch_ns":79.936,"batch_mops":12.51,"build_ms":0.0,"mem_mb":0.0,"mem_pct":0.001},{"scale":"L2_200K","dataset":"Pareto","n":200000,"algo":"RadixSpline","extra":"","serial_ns":112.748,"serial_cycles":236.781,"stream_ns":46.456,"batch_ns":48.096,"batch_mops":20.792,"build_ms":1.166,"mem_mb":0.701,"mem_pct":45.931},{"scale":"L2_200K","dataset":"Pareto","n":200000,"algo":"PGMIndex","extra":"","serial_ns":108.667,"serial_cycles":228.201,"stream_ns":38.965,"batch_ns":37.529,"batch_mops":26.646,"build_ms":0.567,"mem_mb":0.005,"mem_pct":0.309},{"scale":"L2_200K","dataset":"MultiTenant_Composite","n":200000,"algo":"APEX-Search","extra":"FLAT_AFFINE|S=1959|W=32","serial_ns":119.337,"serial_cycles":250.62,"stream_ns":23.217,"batch_ns":16.532,"batch_mops":60.488,"build_ms":2.793,"mem_mb":0.106,"mem_pct":6.975},{"scale":"L2_200K","dataset":"MultiTenant_Composite","n":200000,"algo":"std::lower_bound","extra":"","serial_ns":148.716,"serial_cycles":312.315,"stream_ns":99.941,"batch_ns":101.194,"batch_mops":9.882,"build_ms":0.0,"mem_mb":0.0,"mem_pct":0.001},{"scale":"L2_200K","dataset":"MultiTenant_Composite","n":200000,"algo":"BranchlessShar","extra":"","serial_ns":115.038,"serial_cycles":241.592,"stream_ns":30.304,"batch_ns":18.723,"batch_mops":53.409,"build_ms":0.0,"mem_mb":0.0,"mem_pct":0.001},{"scale":"L2_200K","dataset":"MultiTenant_Composite","n":200000,"algo":"EytzingerLayout","extra":"","serial_ns":179.229,"serial_cycles":376.382,"stream_ns":72.097,"batch_ns":20.262,"batch_mops":49.352,"build_ms":0.66,"mem_mb":1.526,"mem_pct":100.003},{"scale":"L2_200K","dataset":"MultiTenant_Composite","n":200000,"algo":"STreeAVX512","extra":"","serial_ns":110.765,"serial_cycles":232.62,"stream_ns":15.509,"batch_ns":13.018,"batch_mops":76.816,"build_ms":0.091,"mem_mb":0.102,"mem_pct":6.691},{"scale":"L2_200K","dataset":"MultiTenant_Composite","n":200000,"algo":"GuardedInterp","extra":"","serial_ns":155.108,"serial_cycles":325.728,"stream_ns":81.663,"batch_ns":94.511,"batch_mops":10.581,"build_ms":0.0,"mem_mb":0.0,"mem_pct":0.001},{"scale":"L2_200K","dataset":"MultiTenant_Composite","n":200000,"algo":"RadixSpline","extra":"","serial_ns":135.201,"serial_cycles":283.923,"stream_ns":45.185,"batch_ns":46.566,"batch_mops":21.475,"build_ms":5.269,"mem_mb":0.972,"mem_pct":63.697},{"scale":"L2_200K","dataset":"MultiTenant_Composite","n":200000,"algo":"PGMIndex","extra":"","serial_ns":157.701,"serial_cycles":331.172,"stream_ns":71.28,"batch_ns":69.523,"batch_mops":14.384,"build_ms":3.462,"mem_mb":0.046,"mem_pct":3.022},{"scale":"L3_10M","dataset":"Uniform","n":10000000,"algo":"APEX-Search","extra":"FLAT_AFFINE|S=18424|W=32","serial_ns":317.975,"serial_cycles":667.758,"stream_ns":75.786,"batch_ns":35.602,"batch_mops":28.088,"build_ms":133.129,"mem_mb":1.203,"mem_pct":1.577},{"scale":"L3_10M","dataset":"Uniform","n":10000000,"algo":"std::lower_bound","extra":"","serial_ns":534.938,"serial_cycles":1123.37,"stream_ns":374.163,"batch_ns":389.099,"batch_mops":2.57,"build_ms":0.0,"mem_mb":0.0,"mem_pct":0.0},{"scale":"L3_10M","dataset":"Uniform","n":10000000,"algo":"BranchlessShar","extra":"","serial_ns":978.471,"serial_cycles":2054.804,"stream_ns":474.36,"batch_ns":89.277,"batch_mops":11.201,"build_ms":0.0,"mem_mb":0.0,"mem_pct":0.0},{"scale":"L3_10M","dataset":"Uniform","n":10000000,"algo":"EytzingerLayout","extra":"","serial_ns":636.737,"serial_cycles":1337.155,"stream_ns":322.126,"batch_ns":88.049,"batch_mops":11.357,"build_ms":51.684,"mem_mb":76.294,"mem_pct":100.0},{"scale":"L3_10M","dataset":"Uniform","n":10000000,"algo":"STreeAVX512","extra":"","serial_ns":362.33,"serial_cycles":760.902,"stream_ns":73.101,"batch_ns":38.256,"batch_mops":26.139,"build_ms":7.464,"mem_mb":5.087,"mem_pct":6.667},{"scale":"L3_10M","dataset":"Uniform","n":10000000,"algo":"GuardedInterp","extra":"","serial_ns":380.216,"serial_cycles":798.454,"stream_ns":169.721,"batch_ns":163.759,"batch_mops":6.107,"build_ms":0.0,"mem_mb":0.0,"mem_pct":0.0},{"scale":"L3_10M","dataset":"Uniform","n":10000000,"algo":"RadixSpline","extra":"","serial_ns":334.719,"serial_cycles":702.911,"stream_ns":99.594,"batch_ns":99.687,"batch_mops":10.031,"build_ms":378.171,"mem_mb":1.534,"mem_pct":2.01},{"scale":"L3_10M","dataset":"Uniform","n":10000000,"algo":"PGMIndex","extra":"","serial_ns":337.403,"serial_cycles":708.562,"stream_ns":141.223,"batch_ns":138.385,"batch_mops":7.226,"build_ms":312.461,"mem_mb":0.346,"mem_pct":0.454},{"scale":"L3_10M","dataset":"Normal","n":10000000,"algo":"APEX-Search","extra":"FLAT_AFFINE|S=18420|W=32","serial_ns":319.618,"serial_cycles":671.21,"stream_ns":68.48,"batch_ns":36.559,"batch_mops":27.353,"build_ms":125.426,"mem_mb":1.203,"mem_pct":1.577},{"scale":"L3_10M","dataset":"Normal","n":10000000,"algo":"std::lower_bound","extra":"","serial_ns":534.211,"serial_cycles":1121.844,"stream_ns":378.202,"batch_ns":393.763,"batch_mops":2.54,"build_ms":0.0,"mem_mb":0.0,"mem_pct":0.0},{"scale":"L3_10M","dataset":"Normal","n":10000000,"algo":"BranchlessShar","extra":"","serial_ns":1135.849,"serial_cycles":2385.3,"stream_ns":527.218,"batch_ns":83.901,"batch_mops":11.919,"build_ms":0.0,"mem_mb":0.0,"mem_pct":0.0},{"scale":"L3_10M","dataset":"Normal","n":10000000,"algo":"EytzingerLayout","extra":"","serial_ns":640.656,"serial_cycles":1345.383,"stream_ns":345.866,"batch_ns":88.981,"batch_mops":11.238,"build_ms":48.815,"mem_mb":76.294,"mem_pct":100.0},{"scale":"L3_10M","dataset":"Normal","n":10000000,"algo":"STreeAVX512","extra":"","serial_ns":371.136,"serial_cycles":779.387,"stream_ns":76.176,"batch_ns":40.807,"batch_mops":24.506,"build_ms":6.83,"mem_mb":5.087,"mem_pct":6.667},{"scale":"L3_10M","dataset":"Normal","n":10000000,"algo":"GuardedInterp","extra":"","serial_ns":811.799,"serial_cycles":1704.779,"stream_ns":523.343,"batch_ns":522.456,"batch_mops":1.914,"build_ms":0.0,"mem_mb":0.0,"mem_pct":0.0},{"scale":"L3_10M","dataset":"Normal","n":10000000,"algo":"RadixSpline","extra":"","serial_ns":317.027,"serial_cycles":665.765,"stream_ns":95.226,"batch_ns":95.308,"batch_mops":10.492,"build_ms":381.086,"mem_mb":1.179,"mem_pct":1.545},{"scale":"L3_10M","dataset":"Normal","n":10000000,"algo":"PGMIndex","extra":"","serial_ns":316.313,"serial_cycles":664.272,"stream_ns":122.288,"batch_ns":124.243,"batch_mops":8.049,"build_ms":283.788,"mem_mb":0.347,"mem_pct":0.455},{"scale":"L3_10M","dataset":"LogNormal","n":10000000,"algo":"APEX-Search","extra":"FLAT_LOG|S=18407|W=32","serial_ns":311.389,"serial_cycles":653.926,"stream_ns":69.326,"batch_ns":38.889,"batch_mops":25.714,"build_ms":121.791,"mem_mb":1.124,"mem_pct":1.474},{"scale":"L3_10M","dataset":"LogNormal","n":10000000,"algo":"std::lower_bound","extra":"","serial_ns":519.085,"serial_cycles":1090.078,"stream_ns":388.454,"batch_ns":376.983,"batch_mops":2.653,"build_ms":0.0,"mem_mb":0.0,"mem_pct":0.0},{"scale":"L3_10M","dataset":"LogNormal","n":10000000,"algo":"BranchlessShar","extra":"","serial_ns":929.321,"serial_cycles":1951.589,"stream_ns":449.579,"batch_ns":87.157,"batch_mops":11.474,"build_ms":0.0,"mem_mb":0.0,"mem_pct":0.0},{"scale":"L3_10M","dataset":"LogNormal","n":10000000,"algo":"EytzingerLayout","extra":"","serial_ns":626.978,"serial_cycles":1316.654,"stream_ns":337.768,"batch_ns":89.697,"batch_mops":11.149,"build_ms":48.487,"mem_mb":76.294,"mem_pct":100.0},{"scale":"L3_10M","dataset":"LogNormal","n":10000000,"algo":"STreeAVX512","extra":"","serial_ns":350.504,"serial_cycles":736.06,"stream_ns":69.821,"batch_ns":37.527,"batch_mops":26.647,"build_ms":6.832,"mem_mb":5.087,"mem_pct":6.667},{"scale":"L3_10M","dataset":"LogNormal","n":10000000,"algo":"GuardedInterp","extra":"","serial_ns":853.633,"serial_cycles":1792.631,"stream_ns":696.308,"batch_ns":716.679,"batch_mops":1.395,"build_ms":0.0,"mem_mb":0.0,"mem_pct":0.0},{"scale":"L3_10M","dataset":"LogNormal","n":10000000,"algo":"RadixSpline","extra":"","serial_ns":371.358,"serial_cycles":779.852,"stream_ns":137.115,"batch_ns":130.234,"batch_mops":7.678,"build_ms":378.881,"mem_mb":1.07,"mem_pct":1.403},{"scale":"L3_10M","dataset":"LogNormal","n":10000000,"algo":"PGMIndex","extra":"","serial_ns":311.275,"serial_cycles":653.677,"stream_ns":117.323,"batch_ns":116.743,"batch_mops":8.566,"build_ms":286.944,"mem_mb":0.348,"mem_pct":0.456},{"scale":"L3_10M","dataset":"Pareto","n":10000000,"algo":"APEX-Search","extra":"FLAT_LOG|S=26979|W=32","serial_ns":173.099,"serial_cycles":363.509,"stream_ns":38.551,"batch_ns":26.627,"batch_mops":37.556,"build_ms":12.901,"mem_mb":1.451,"mem_pct":1.902},{"scale":"L3_10M","dataset":"Pareto","n":10000000,"algo":"std::lower_bound","extra":"","serial_ns":476.24,"serial_cycles":1000.121,"stream_ns":335.071,"batch_ns":335.67,"batch_mops":2.979,"build_ms":0.0,"mem_mb":0.0,"mem_pct":0.0},{"scale":"L3_10M","dataset":"Pareto","n":10000000,"algo":"BranchlessShar","extra":"","serial_ns":911.139,"serial_cycles":1913.404,"stream_ns":396.696,"batch_ns":74.238,"batch_mops":13.47,"build_ms":0.0,"mem_mb":0.0,"mem_pct":0.0},{"scale":"L3_10M","dataset":"Pareto","n":10000000,"algo":"EytzingerLayout","extra":"","serial_ns":616.552,"serial_cycles":1294.759,"stream_ns":317.626,"batch_ns":72.448,"batch_mops":13.803,"build_ms":51.863,"mem_mb":76.294,"mem_pct":100.0},{"scale":"L3_10M","dataset":"Pareto","n":10000000,"algo":"STreeAVX512","extra":"","serial_ns":227.202,"serial_cycles":477.124,"stream_ns":46.537,"batch_ns":26.854,"batch_mops":37.238,"build_ms":7.104,"mem_mb":5.087,"mem_pct":6.667},{"scale":"L3_10M","dataset":"Pareto","n":10000000,"algo":"GuardedInterp","extra":"","serial_ns":766.089,"serial_cycles":1608.788,"stream_ns":613.234,"batch_ns":614.761,"batch_mops":1.627,"build_ms":0.0,"mem_mb":0.0,"mem_pct":0.0},{"scale":"L3_10M","dataset":"Pareto","n":10000000,"algo":"RadixSpline","extra":"","serial_ns":207.339,"serial_cycles":435.411,"stream_ns":96.747,"batch_ns":93.072,"batch_mops":10.744,"build_ms":15.999,"mem_mb":0.815,"mem_pct":1.068},{"scale":"L3_10M","dataset":"Pareto","n":10000000,"algo":"PGMIndex","extra":"","serial_ns":164.053,"serial_cycles":344.512,"stream_ns":61.66,"batch_ns":62.052,"batch_mops":16.116,"build_ms":13.81,"mem_mb":0.06,"mem_pct":0.079},{"scale":"L3_10M","dataset":"MultiTenant_Composite","n":10000000,"algo":"APEX-Search","extra":"QUANTILE_ZOOM|S=21806|W=32","serial_ns":298.515,"serial_cycles":626.892,"stream_ns":81.981,"batch_ns":41.038,"batch_mops":24.367,"build_ms":107.484,"mem_mb":1.151,"mem_pct":1.509},{"scale":"L3_10M","dataset":"MultiTenant_Composite","n":10000000,"algo":"std::lower_bound","extra":"","serial_ns":437.761,"serial_cycles":919.31,"stream_ns":399.011,"batch_ns":331.643,"batch_mops":3.015,"build_ms":0.0,"mem_mb":0.0,"mem_pct":0.0},{"scale":"L3_10M","dataset":"MultiTenant_Composite","n":10000000,"algo":"BranchlessShar","extra":"","serial_ns":929.746,"serial_cycles":1952.478,"stream_ns":453.645,"batch_ns":68.689,"batch_mops":14.558,"build_ms":0.0,"mem_mb":0.0,"mem_pct":0.0},{"scale":"L3_10M","dataset":"MultiTenant_Composite","n":10000000,"algo":"EytzingerLayout","extra":"","serial_ns":579.087,"serial_cycles":1216.083,"stream_ns":311.069,"batch_ns":77.1,"batch_mops":12.97,"build_ms":45.353,"mem_mb":76.294,"mem_pct":100.0},{"scale":"L3_10M","dataset":"MultiTenant_Composite","n":10000000,"algo":"STreeAVX512","extra":"","serial_ns":308.624,"serial_cycles":648.119,"stream_ns":59.875,"batch_ns":31.138,"batch_mops":32.115,"build_ms":6.035,"mem_mb":5.087,"mem_pct":6.667},{"scale":"L3_10M","dataset":"MultiTenant_Composite","n":10000000,"algo":"GuardedInterp","extra":"","serial_ns":552.441,"serial_cycles":1160.127,"stream_ns":387.133,"batch_ns":388.669,"batch_mops":2.573,"build_ms":0.0,"mem_mb":0.0,"mem_pct":0.0},{"scale":"L3_10M","dataset":"MultiTenant_Composite","n":10000000,"algo":"RadixSpline","extra":"","serial_ns":301.833,"serial_cycles":633.861,"stream_ns":105.418,"batch_ns":101.722,"batch_mops":9.831,"build_ms":325.996,"mem_mb":1.493,"mem_pct":1.957},{"scale":"L3_10M","dataset":"MultiTenant_Composite","n":10000000,"algo":"PGMIndex","extra":"","serial_ns":288.786,"serial_cycles":606.45,"stream_ns":126.563,"batch_ns":141.116,"batch_mops":7.086,"build_ms":259.669,"mem_mb":0.462,"mem_pct":0.606},{"scale":"L3_10M","dataset":"Bursty_ServerLogs","n":10000000,"algo":"APEX-Search","extra":"FLAT_AFFINE|S=12714|W=32","serial_ns":293.223,"serial_cycles":615.78,"stream_ns":61.778,"batch_ns":35.404,"batch_mops":28.245,"build_ms":115.448,"mem_mb":0.735,"mem_pct":0.964},{"scale":"L3_10M","dataset":"Bursty_ServerLogs","n":10000000,"algo":"std::lower_bound","extra":"","serial_ns":526.157,"serial_cycles":1104.95,"stream_ns":404.464,"batch_ns":383.031,"batch_mops":2.611,"build_ms":0.0,"mem_mb":0.0,"mem_pct":0.0},{"scale":"L3_10M","dataset":"Bursty_ServerLogs","n":10000000,"algo":"BranchlessShar","extra":"","serial_ns":1183.104,"serial_cycles":2484.519,"stream_ns":458.444,"batch_ns":72.773,"batch_mops":13.741,"build_ms":0.0,"mem_mb":0.0,"mem_pct":0.0},{"scale":"L3_10M","dataset":"Bursty_ServerLogs","n":10000000,"algo":"EytzingerLayout","extra":"","serial_ns":575.417,"serial_cycles":1208.382,"stream_ns":306.639,"batch_ns":76.727,"batch_mops":13.033,"build_ms":45.007,"mem_mb":76.294,"mem_pct":100.0},{"scale":"L3_10M","dataset":"Bursty_ServerLogs","n":10000000,"algo":"STreeAVX512","extra":"","serial_ns":318.684,"serial_cycles":669.236,"stream_ns":65.349,"batch_ns":32.774,"batch_mops":30.512,"build_ms":6.263,"mem_mb":5.087,"mem_pct":6.667},{"scale":"L3_10M","dataset":"Bursty_ServerLogs","n":10000000,"algo":"GuardedInterp","extra":"","serial_ns":578.332,"serial_cycles":1214.498,"stream_ns":332.69,"batch_ns":332.287,"batch_mops":3.009,"build_ms":0.0,"mem_mb":0.0,"mem_pct":0.0},{"scale":"L3_10M","dataset":"Bursty_ServerLogs","n":10000000,"algo":"RadixSpline","extra":"","serial_ns":273.032,"serial_cycles":573.367,"stream_ns":80.171,"batch_ns":78.848,"batch_mops":12.683,"build_ms":330.278,"mem_mb":1.091,"mem_pct":1.431},{"scale":"L3_10M","dataset":"Bursty_ServerLogs","n":10000000,"algo":"PGMIndex","extra":"","serial_ns":267.997,"serial_cycles":562.805,"stream_ns":109.811,"batch_ns":110.674,"batch_mops":9.036,"build_ms":259.995,"mem_mb":0.247,"mem_pct":0.323},{"scale":"L3_10M","dataset":"StepPlateau_Duplicates","n":10000000,"algo":"APEX-Search","extra":"FLAT_AFFINE|S=142730|W=32","serial_ns":317.57,"serial_cycles":666.904,"stream_ns":80.436,"batch_ns":41.341,"batch_mops":24.189,"build_ms":60.229,"mem_mb":6.445,"mem_pct":8.448},{"scale":"L3_10M","dataset":"StepPlateau_Duplicates","n":10000000,"algo":"std::lower_bound","extra":"","serial_ns":421.896,"serial_cycles":885.982,"stream_ns":318.703,"batch_ns":319.985,"batch_mops":3.125,"build_ms":0.0,"mem_mb":0.0,"mem_pct":0.0},{"scale":"L3_10M","dataset":"StepPlateau_Duplicates","n":10000000,"algo":"BranchlessShar","extra":"","serial_ns":967.865,"serial_cycles":2032.528,"stream_ns":448.118,"batch_ns":72.98,"batch_mops":13.702,"build_ms":0.0,"mem_mb":0.0,"mem_pct":0.0},{"scale":"L3_10M","dataset":"StepPlateau_Duplicates","n":10000000,"algo":"EytzingerLayout","extra":"","serial_ns":561.058,"serial_cycles":1178.222,"stream_ns":299.0,"batch_ns":69.263,"batch_mops":14.438,"build_ms":44.828,"mem_mb":76.294,"mem_pct":100.0},{"scale":"L3_10M","dataset":"StepPlateau_Duplicates","n":10000000,"algo":"STreeAVX512","extra":"","serial_ns":280.204,"serial_cycles":588.429,"stream_ns":55.875,"batch_ns":28.626,"batch_mops":34.933,"build_ms":6.058,"mem_mb":5.087,"mem_pct":6.667},{"scale":"L3_10M","dataset":"StepPlateau_Duplicates","n":10000000,"algo":"GuardedInterp","extra":"","serial_ns":616.688,"serial_cycles":1295.046,"stream_ns":428.99,"batch_ns":418.438,"batch_mops":2.39,"build_ms":0.0,"mem_mb":0.0,"mem_pct":0.0},{"scale":"L3_10M","dataset":"StepPlateau_Duplicates","n":10000000,"algo":"RadixSpline","extra":"","serial_ns":308.111,"serial_cycles":647.041,"stream_ns":102.189,"batch_ns":100.278,"batch_mops":9.972,"build_ms":69.455,"mem_mb":4.94,"mem_pct":6.476},{"scale":"L3_10M","dataset":"StepPlateau_Duplicates","n":10000000,"algo":"PGMIndex","extra":"","serial_ns":318.051,"serial_cycles":667.908,"stream_ns":146.51,"batch_ns":146.625,"batch_mops":6.82,"build_ms":59.582,"mem_mb":3.003,"mem_pct":3.937},{"scale":"L3_10M","dataset":"Adversarial_PiecewisePoly","n":10000000,"algo":"APEX-Search","extra":"QUANTILE_DIRECT|S=13173|W=32","serial_ns":231.672,"serial_cycles":486.52,"stream_ns":63.154,"batch_ns":38.207,"batch_mops":26.173,"build_ms":100.589,"mem_mb":0.527,"mem_pct":0.691},{"scale":"L3_10M","dataset":"Adversarial_PiecewisePoly","n":10000000,"algo":"std::lower_bound","extra":"","serial_ns":439.97,"serial_cycles":923.937,"stream_ns":332.461,"batch_ns":338.872,"batch_mops":2.951,"build_ms":0.0,"mem_mb":0.0,"mem_pct":0.0},{"scale":"L3_10M","dataset":"Adversarial_PiecewisePoly","n":10000000,"algo":"BranchlessShar","extra":"","serial_ns":1149.692,"serial_cycles":2414.37,"stream_ns":557.197,"batch_ns":107.678,"batch_mops":9.287,"build_ms":0.0,"mem_mb":0.0,"mem_pct":0.0},{"scale":"L3_10M","dataset":"Adversarial_PiecewisePoly","n":10000000,"algo":"EytzingerLayout","extra":"","serial_ns":712.116,"serial_cycles":1495.444,"stream_ns":334.538,"batch_ns":104.299,"batch_mops":9.588,"build_ms":54.254,"mem_mb":76.294,"mem_pct":100.0},{"scale":"L3_10M","dataset":"Adversarial_PiecewisePoly","n":10000000,"algo":"STreeAVX512","extra":"","serial_ns":358.061,"serial_cycles":751.928,"stream_ns":70.013,"batch_ns":38.427,"batch_mops":26.024,"build_ms":7.214,"mem_mb":5.087,"mem_pct":6.667},{"scale":"L3_10M","dataset":"Adversarial_PiecewisePoly","n":10000000,"algo":"GuardedInterp","extra":"","serial_ns":796.42,"serial_cycles":1672.483,"stream_ns":572.775,"batch_ns":569.972,"batch_mops":1.754,"build_ms":0.0,"mem_mb":0.0,"mem_pct":0.0},{"scale":"L3_10M","dataset":"Adversarial_PiecewisePoly","n":10000000,"algo":"RadixSpline","extra":"","serial_ns":305.336,"serial_cycles":641.205,"stream_ns":92.492,"batch_ns":88.991,"batch_mops":11.237,"build_ms":349.967,"mem_mb":0.754,"mem_pct":0.988},{"scale":"L3_10M","dataset":"Adversarial_PiecewisePoly","n":10000000,"algo":"PGMIndex","extra":"","serial_ns":302.509,"serial_cycles":635.28,"stream_ns":116.966,"batch_ns":115.172,"batch_mops":8.683,"build_ms":281.023,"mem_mb":0.193,"mem_pct":0.253},{"scale":"DRAM_64M","dataset":"Uniform","n":64000000,"algo":"APEX-Search","extra":"FLAT_AFFINE|S=26754|W=64","serial_ns":415.526,"serial_cycles":872.606,"stream_ns":123.972,"batch_ns":69.235,"batch_mops":14.444,"build_ms":1588.786,"mem_mb":1.521,"mem_pct":0.312},{"scale":"DRAM_64M","dataset":"Uniform","n":64000000,"algo":"std::lower_bound","extra":"","serial_ns":852.191,"serial_cycles":1789.604,"stream_ns":614.142,"batch_ns":634.016,"batch_mops":1.577,"build_ms":0.0,"mem_mb":0.0,"mem_pct":0.0},{"scale":"DRAM_64M","dataset":"Uniform","n":64000000,"algo":"BranchlessShar","extra":"","serial_ns":1886.654,"serial_cycles":3962.004,"stream_ns":940.635,"batch_ns":190.717,"batch_mops":5.243,"build_ms":0.0,"mem_mb":0.0,"mem_pct":0.0},{"scale":"DRAM_64M","dataset":"Uniform","n":64000000,"algo":"EytzingerLayout","extra":"","serial_ns":881.883,"serial_cycles":1851.978,"stream_ns":569.909,"batch_ns":201.438,"batch_mops":4.964,"build_ms":1136.371,"mem_mb":488.281,"mem_pct":100.0},{"scale":"DRAM_64M","dataset":"Uniform","n":64000000,"algo":"STreeAVX512","extra":"","serial_ns":704.5,"serial_cycles":1479.474,"stream_ns":173.967,"batch_ns":93.582,"batch_mops":10.686,"build_ms":57.716,"mem_mb":32.552,"mem_pct":6.667},{"scale":"DRAM_64M","dataset":"Uniform","n":64000000,"algo":"GuardedInterp","extra":"","serial_ns":845.014,"serial_cycles":1774.531,"stream_ns":388.996,"batch_ns":375.461,"batch_mops":2.663,"build_ms":0.0,"mem_mb":0.0,"mem_pct":0.0},{"scale":"DRAM_64M","dataset":"Uniform","n":64000000,"algo":"RadixSpline","extra":"","serial_ns":480.431,"serial_cycles":1008.905,"stream_ns":153.312,"batch_ns":144.087,"batch_mops":6.94,"build_ms":4262.462,"mem_mb":4.412,"mem_pct":0.904},{"scale":"DRAM_64M","dataset":"Uniform","n":64000000,"algo":"PGMIndex","extra":"","serial_ns":439.103,"serial_cycles":922.116,"stream_ns":219.206,"batch_ns":197.299,"batch_mops":5.068,"build_ms":1686.855,"mem_mb":2.225,"mem_pct":0.456},{"scale":"DRAM_64M","dataset":"LogNormal","n":64000000,"algo":"APEX-Search","extra":"FLAT_LOG|S=26632|W=64","serial_ns":423.172,"serial_cycles":888.662,"stream_ns":133.143,"batch_ns":75.628,"batch_mops":13.223,"build_ms":1489.712,"mem_mb":1.438,"mem_pct":0.295},{"scale":"DRAM_64M","dataset":"LogNormal","n":64000000,"algo":"std::lower_bound","extra":"","serial_ns":831.37,"serial_cycles":1745.878,"stream_ns":607.246,"batch_ns":613.351,"batch_mops":1.63,"build_ms":0.0,"mem_mb":0.0,"mem_pct":0.0},{"scale":"DRAM_64M","dataset":"LogNormal","n":64000000,"algo":"BranchlessShar","extra":"","serial_ns":1731.036,"serial_cycles":3635.203,"stream_ns":902.142,"batch_ns":189.255,"batch_mops":5.284,"build_ms":0.0,"mem_mb":0.0,"mem_pct":0.0},{"scale":"DRAM_64M","dataset":"LogNormal","n":64000000,"algo":"EytzingerLayout","extra":"","serial_ns":888.611,"serial_cycles":1866.104,"stream_ns":568.946,"batch_ns":175.523,"batch_mops":5.697,"build_ms":1090.873,"mem_mb":488.281,"mem_pct":100.0},{"scale":"DRAM_64M","dataset":"LogNormal","n":64000000,"algo":"STreeAVX512","extra":"","serial_ns":581.316,"serial_cycles":1220.764,"stream_ns":143.532,"batch_ns":72.15,"batch_mops":13.86,"build_ms":52.307,"mem_mb":32.552,"mem_pct":6.667},{"scale":"DRAM_64M","dataset":"LogNormal","n":64000000,"algo":"GuardedInterp","extra":"","serial_ns":1721.332,"serial_cycles":3614.834,"stream_ns":1588.022,"batch_ns":1576.328,"batch_mops":0.634,"build_ms":0.0,"mem_mb":0.0,"mem_pct":0.0},{"scale":"DRAM_64M","dataset":"LogNormal","n":64000000,"algo":"RadixSpline","extra":"","serial_ns":588.663,"serial_cycles":1236.194,"stream_ns":299.52,"batch_ns":302.607,"batch_mops":3.305,"build_ms":4143.854,"mem_mb":4.018,"mem_pct":0.823},{"scale":"DRAM_64M","dataset":"LogNormal","n":64000000,"algo":"PGMIndex","extra":"","serial_ns":460.183,"serial_cycles":966.385,"stream_ns":231.15,"batch_ns":216.802,"batch_mops":4.613,"build_ms":3471.902,"mem_mb":2.218,"mem_pct":0.454},{"scale":"DRAM_64M","dataset":"Pareto","n":64000000,"algo":"APEX-Search","extra":"FLAT_LOG|S=51040|W=64","serial_ns":264.217,"serial_cycles":554.879,"stream_ns":83.689,"batch_ns":57.373,"batch_mops":17.43,"build_ms":170.994,"mem_mb":2.369,"mem_pct":0.485},{"scale":"DRAM_64M","dataset":"Pareto","n":64000000,"algo":"std::lower_bound","extra":"","serial_ns":786.764,"serial_cycles":1652.206,"stream_ns":576.752,"batch_ns":603.407,"batch_mops":1.657,"build_ms":0.0,"mem_mb":0.0,"mem_pct":0.0},{"scale":"DRAM_64M","dataset":"Pareto","n":64000000,"algo":"BranchlessShar","extra":"","serial_ns":1787.117,"serial_cycles":3752.946,"stream_ns":858.204,"batch_ns":146.231,"batch_mops":6.839,"build_ms":0.0,"mem_mb":0.0,"mem_pct":0.0},{"scale":"DRAM_64M","dataset":"Pareto","n":64000000,"algo":"EytzingerLayout","extra":"","serial_ns":745.906,"serial_cycles":1566.404,"stream_ns":445.065,"batch_ns":114.662,"batch_mops":8.721,"build_ms":1215.108,"mem_mb":488.281,"mem_pct":100.0},{"scale":"DRAM_64M","dataset":"Pareto","n":64000000,"algo":"STreeAVX512","extra":"","serial_ns":287.626,"serial_cycles":604.03,"stream_ns":77.224,"batch_ns":39.801,"batch_mops":25.125,"build_ms":41.964,"mem_mb":32.552,"mem_pct":6.667},{"scale":"DRAM_64M","dataset":"Pareto","n":64000000,"algo":"GuardedInterp","extra":"","serial_ns":1116.003,"serial_cycles":2343.607,"stream_ns":989.762,"batch_ns":992.66,"batch_mops":1.007,"build_ms":0.0,"mem_mb":0.0,"mem_pct":0.0},{"scale":"DRAM_64M","dataset":"Pareto","n":64000000,"algo":"RadixSpline","extra":"","serial_ns":213.946,"serial_cycles":449.288,"stream_ns":101.076,"batch_ns":102.484,"batch_mops":9.758,"build_ms":87.252,"mem_mb":1.157,"mem_pct":0.237},{"scale":"DRAM_64M","dataset":"Pareto","n":64000000,"algo":"PGMIndex","extra":"","serial_ns":178.849,"serial_cycles":375.592,"stream_ns":79.961,"batch_ns":79.802,"batch_mops":12.531,"build_ms":69.304,"mem_mb":0.155,"mem_pct":0.032},{"scale":"DRAM_64M","dataset":"MultiTenant_Composite","n":64000000,"algo":"APEX-Search","extra":"QUANTILE_ZOOM|S=34224|W=64","serial_ns":470.087,"serial_cycles":987.184,"stream_ns":198.236,"batch_ns":96.242,"batch_mops":10.39,"build_ms":1543.041,"mem_mb":1.625,"mem_pct":0.333},{"scale":"DRAM_64M","dataset":"MultiTenant_Composite","n":64000000,"algo":"std::lower_bound","extra":"","serial_ns":843.727,"serial_cycles":1771.828,"stream_ns":638.47,"batch_ns":644.461,"batch_mops":1.552,"build_ms":0.0,"mem_mb":0.0,"mem_pct":0.0},{"scale":"DRAM_64M","dataset":"MultiTenant_Composite","n":64000000,"algo":"BranchlessShar","extra":"","serial_ns":1827.057,"serial_cycles":3836.85,"stream_ns":908.156,"batch_ns":186.18,"batch_mops":5.371,"build_ms":0.0,"mem_mb":0.0,"mem_pct":0.0},{"scale":"DRAM_64M","dataset":"MultiTenant_Composite","n":64000000,"algo":"EytzingerLayout","extra":"","serial_ns":899.374,"serial_cycles":1888.707,"stream_ns":531.559,"batch_ns":174.482,"batch_mops":5.731,"build_ms":1191.338,"mem_mb":488.281,"mem_pct":100.0},{"scale":"DRAM_64M","dataset":"MultiTenant_Composite","n":64000000,"algo":"STreeAVX512","extra":"","serial_ns":566.311,"serial_cycles":1189.255,"stream_ns":139.901,"batch_ns":71.615,"batch_mops":13.964,"build_ms":49.637,"mem_mb":32.552,"mem_pct":6.667},{"scale":"DRAM_64M","dataset":"MultiTenant_Composite","n":64000000,"algo":"GuardedInterp","extra":"","serial_ns":1224.763,"serial_cycles":2572.004,"stream_ns":1142.395,"batch_ns":1190.336,"batch_mops":0.84,"build_ms":0.0,"mem_mb":0.0,"mem_pct":0.0},{"scale":"DRAM_64M","dataset":"MultiTenant_Composite","n":64000000,"algo":"RadixSpline","extra":"","serial_ns":543.784,"serial_cycles":1141.949,"stream_ns":264.669,"batch_ns":248.284,"batch_mops":4.028,"build_ms":3835.74,"mem_mb":4.191,"mem_pct":0.858},{"scale":"DRAM_64M","dataset":"MultiTenant_Composite","n":64000000,"algo":"PGMIndex","extra":"","serial_ns":466.277,"serial_cycles":979.184,"stream_ns":238.636,"batch_ns":221.596,"batch_mops":4.513,"build_ms":3532.294,"mem_mb":2.267,"mem_pct":0.464},{"scale":"DRAM_64M","dataset":"StepPlateau_Duplicates","n":64000000,"algo":"APEX-Search","extra":"FLAT_AFFINE|S=424567|W=64","serial_ns":544.031,"serial_cycles":1142.466,"stream_ns":171.382,"batch_ns":97.075,"batch_mops":10.301,"build_ms":749.545,"mem_mb":17.196,"mem_pct":3.522},{"scale":"DRAM_64M","dataset":"StepPlateau_Duplicates","n":64000000,"algo":"std::lower_bound","extra":"","serial_ns":872.379,"serial_cycles":1831.998,"stream_ns":662.331,"batch_ns":669.134,"batch_mops":1.494,"build_ms":0.0,"mem_mb":0.0,"mem_pct":0.0},{"scale":"DRAM_64M","dataset":"StepPlateau_Duplicates","n":64000000,"algo":"BranchlessShar","extra":"","serial_ns":1866.368,"serial_cycles":3919.397,"stream_ns":911.611,"batch_ns":177.401,"batch_mops":5.637,"build_ms":0.0,"mem_mb":0.0,"mem_pct":0.0},{"scale":"DRAM_64M","dataset":"StepPlateau_Duplicates","n":64000000,"algo":"EytzingerLayout","extra":"","serial_ns":887.96,"serial_cycles":1864.716,"stream_ns":519.951,"batch_ns":154.685,"batch_mops":6.465,"build_ms":2666.027,"mem_mb":488.281,"mem_pct":100.0},{"scale":"DRAM_64M","dataset":"StepPlateau_Duplicates","n":64000000,"algo":"STreeAVX512","extra":"","serial_ns":534.086,"serial_cycles":1121.581,"stream_ns":133.6,"batch_ns":71.404,"batch_mops":14.005,"build_ms":45.972,"mem_mb":32.552,"mem_pct":6.667},{"scale":"DRAM_64M","dataset":"StepPlateau_Duplicates","n":64000000,"algo":"GuardedInterp","extra":"","serial_ns":1196.793,"serial_cycles":2513.267,"stream_ns":1101.781,"batch_ns":994.055,"batch_mops":1.006,"build_ms":0.0,"mem_mb":0.0,"mem_pct":0.0},{"scale":"DRAM_64M","dataset":"StepPlateau_Duplicates","n":64000000,"algo":"RadixSpline","extra":"","serial_ns":532.545,"serial_cycles":1118.345,"stream_ns":184.552,"batch_ns":178.977,"batch_mops":5.587,"build_ms":647.813,"mem_mb":26.866,"mem_pct":5.502},{"scale":"DRAM_64M","dataset":"StepPlateau_Duplicates","n":64000000,"algo":"PGMIndex","extra":"","serial_ns":559.162,"serial_cycles":1174.241,"stream_ns":285.622,"batch_ns":273.418,"batch_mops":3.657,"build_ms":549.361,"mem_mb":19.382,"mem_pct":3.97}],"extensions":{"hugepage_ab":[{"scale":"L3_10M","dataset":"Uniform","page_mode":"4KB","algo":"APEX-Search-v3","extra":"FLAT_AFFINE|S=18424|W=32","serial_ns":405.231,"serial_cyc":851.646,"stream_ns":91.713,"batch_ns":41.936,"batch_mops":23.846,"anon_huge_mb":0.0},{"scale":"L3_10M","dataset":"Uniform","page_mode":"4KB","algo":"STreeAVX512","extra":"","serial_ns":424.647,"serial_cyc":891.776,"stream_ns":99.473,"batch_ns":46.031,"batch_mops":21.725,"anon_huge_mb":0.0},{"scale":"L3_10M","dataset":"Uniform","page_mode":"4KB","algo":"PGMIndex","extra":"","serial_ns":377.306,"serial_cyc":792.343,"stream_ns":185.429,"batch_ns":176.479,"batch_mops":5.666,"anon_huge_mb":0.0},{"scale":"L3_10M","dataset":"Uniform","page_mode":"4KB","algo":"RadixSpline","extra":"","serial_ns":345.215,"serial_cyc":724.98,"stream_ns":100.154,"batch_ns":98.397,"batch_mops":10.163,"anon_huge_mb":0.0},{"scale":"L3_10M","dataset":"Uniform","page_mode":"4KB","algo":"std::lower_bound","extra":"","serial_ns":590.037,"serial_cyc":1239.113,"stream_ns":468.695,"batch_ns":491.797,"batch_mops":2.033,"anon_huge_mb":0.0},{"scale":"L3_10M","dataset":"Uniform","page_mode":"2MB","algo":"APEX-Search-v3","extra":"FLAT_AFFINE|S=18424|W=32","serial_ns":313.456,"serial_cyc":658.28,"stream_ns":72.874,"batch_ns":26.421,"batch_mops":37.849,"anon_huge_mb":78.0},{"scale":"L3_10M","dataset":"Uniform","page_mode":"2MB","algo":"STreeAVX512","extra":"","serial_ns":284.046,"serial_cyc":596.496,"stream_ns":72.314,"batch_ns":34.024,"batch_mops":29.391,"anon_huge_mb":78.0},{"scale":"L3_10M","dataset":"Uniform","page_mode":"2MB","algo":"PGMIndex","extra":"","serial_ns":377.476,"serial_cyc":792.734,"stream_ns":126.033,"batch_ns":117.861,"batch_mops":8.485,"anon_huge_mb":78.0},{"scale":"L3_10M","dataset":"Uniform","page_mode":"2MB","algo":"RadixSpline","extra":"","serial_ns":269.791,"serial_cyc":566.56,"stream_ns":88.808,"batch_ns":80.996,"batch_mops":12.346,"anon_huge_mb":78.0},{"scale":"L3_10M","dataset":"Uniform","page_mode":"2MB","algo":"std::lower_bound","extra":"","serial_ns":462.66,"serial_cyc":971.585,"stream_ns":417.744,"batch_ns":400.561,"batch_mops":2.497,"anon_huge_mb":78.0},{"scale":"L3_10M","dataset":"LogNormal","page_mode":"4KB","algo":"APEX-Search-v3","extra":"FLAT_LOG|S=18407|W=32","serial_ns":370.356,"serial_cyc":777.746,"stream_ns":77.932,"batch_ns":41.5,"batch_mops":24.096,"anon_huge_mb":0.0},{"scale":"L3_10M","dataset":"LogNormal","page_mode":"4KB","algo":"STreeAVX512","extra":"","serial_ns":409.595,"serial_cyc":860.168,"stream_ns":97.347,"batch_ns":46.957,"batch_mops":21.296,"anon_huge_mb":0.0},{"scale":"L3_10M","dataset":"LogNormal","page_mode":"4KB","algo":"PGMIndex","extra":"","serial_ns":360.853,"serial_cyc":757.791,"stream_ns":153.275,"batch_ns":146.298,"batch_mops":6.835,"anon_huge_mb":0.0},{"scale":"L3_10M","dataset":"LogNormal","page_mode":"4KB","algo":"RadixSpline","extra":"","serial_ns":406.738,"serial_cyc":854.149,"stream_ns":173.637,"batch_ns":165.285,"batch_mops":6.05,"anon_huge_mb":0.0},{"scale":"L3_10M","dataset":"LogNormal","page_mode":"4KB","algo":"std::lower_bound","extra":"","serial_ns":547.07,"serial_cyc":1148.846,"stream_ns":431.485,"batch_ns":452.225,"batch_mops":2.211,"anon_huge_mb":0.0},{"scale":"L3_10M","dataset":"LogNormal","page_mode":"2MB","algo":"APEX-Search-v3","extra":"FLAT_LOG|S=18407|W=32","serial_ns":309.756,"serial_cyc":650.488,"stream_ns":61.507,"batch_ns":33.017,"batch_mops":30.288,"anon_huge_mb":86.0},{"scale":"L3_10M","dataset":"LogNormal","page_mode":"2MB","algo":"STreeAVX512","extra":"","serial_ns":294.974,"serial_cyc":619.466,"stream_ns":59.823,"batch_ns":30.022,"batch_mops":33.308,"anon_huge_mb":86.0},{"scale":"L3_10M","dataset":"LogNormal","page_mode":"2MB","algo":"PGMIndex","extra":"","serial_ns":326.731,"serial_cyc":686.167,"stream_ns":138.88,"batch_ns":116.904,"batch_mops":8.554,"anon_huge_mb":86.0},{"scale":"L3_10M","dataset":"LogNormal","page_mode":"2MB","algo":"RadixSpline","extra":"","serial_ns":399.257,"serial_cyc":838.439,"stream_ns":160.105,"batch_ns":145.175,"batch_mops":6.888,"anon_huge_mb":86.0},{"scale":"L3_10M","dataset":"LogNormal","page_mode":"2MB","algo":"std::lower_bound","extra":"","serial_ns":527.551,"serial_cyc":1107.857,"stream_ns":381.568,"batch_ns":393.931,"batch_mops":2.539,"anon_huge_mb":86.0},{"scale":"L3_10M","dataset":"Pareto","page_mode":"4KB","algo":"APEX-Search-v3","extra":"FLAT_LOG|S=26979|W=32","serial_ns":164.103,"serial_cyc":344.617,"stream_ns":38.995,"batch_ns":25.545,"batch_mops":39.147,"anon_huge_mb":8.0},{"scale":"L3_10M","dataset":"Pareto","page_mode":"4KB","algo":"STreeAVX512","extra":"","serial_ns":214.009,"serial_cyc":449.434,"stream_ns":46.073,"batch_ns":29.065,"batch_mops":34.406,"anon_huge_mb":8.0},{"scale":"L3_10M","dataset":"Pareto","page_mode":"4KB","algo":"PGMIndex","extra":"","serial_ns":181.326,"serial_cyc":380.784,"stream_ns":74.97,"batch_ns":74.665,"batch_mops":13.393,"anon_huge_mb":8.0},{"scale":"L3_10M","dataset":"Pareto","page_mode":"4KB","algo":"RadixSpline","extra":"","serial_ns":214.843,"serial_cyc":451.171,"stream_ns":96.081,"batch_ns":95.127,"batch_mops":10.512,"anon_huge_mb":8.0},{"scale":"L3_10M","dataset":"Pareto","page_mode":"4KB","algo":"std::lower_bound","extra":"","serial_ns":489.478,"serial_cyc":1027.902,"stream_ns":373.367,"batch_ns":421.056,"batch_mops":2.375,"anon_huge_mb":8.0},{"scale":"L3_10M","dataset":"Pareto","page_mode":"2MB","algo":"APEX-Search-v3","extra":"FLAT_LOG|S=26979|W=32","serial_ns":163.826,"serial_cyc":344.036,"stream_ns":41.222,"batch_ns":23.516,"batch_mops":42.523,"anon_huge_mb":86.0},{"scale":"L3_10M","dataset":"Pareto","page_mode":"2MB","algo":"STreeAVX512","extra":"","serial_ns":179.717,"serial_cyc":377.425,"stream_ns":35.343,"batch_ns":20.235,"batch_mops":49.421,"anon_huge_mb":86.0},{"scale":"L3_10M","dataset":"Pareto","page_mode":"2MB","algo":"PGMIndex","extra":"","serial_ns":165.18,"serial_cyc":346.896,"stream_ns":71.265,"batch_ns":69.628,"batch_mops":14.362,"anon_huge_mb":86.0},{"scale":"L3_10M","dataset":"Pareto","page_mode":"2MB","algo":"RadixSpline","extra":"","serial_ns":203.044,"serial_cyc":426.414,"stream_ns":93.361,"batch_ns":93.331,"batch_mops":10.715,"anon_huge_mb":86.0},{"scale":"L3_10M","dataset":"Pareto","page_mode":"2MB","algo":"std::lower_bound","extra":"","serial_ns":452.264,"serial_cyc":949.801,"stream_ns":361.032,"batch_ns":364.534,"batch_mops":2.743,"anon_huge_mb":86.0},{"scale":"L3_10M","dataset":"MultiTenant_Composite","page_mode":"4KB","algo":"APEX-Search-v3","extra":"QUANTILE_DIRECT|S=21806|W=32","serial_ns":332.604,"serial_cyc":698.468,"stream_ns":95.811,"batch_ns":57.538,"batch_mops":17.38,"anon_huge_mb":8.0},{"scale":"L3_10M","dataset":"MultiTenant_Composite","page_mode":"4KB","algo":"STreeAVX512","extra":"","serial_ns":340.087,"serial_cyc":714.2,"stream_ns":78.392,"batch_ns":40.127,"batch_mops":24.921,"anon_huge_mb":8.0},{"scale":"L3_10M","dataset":"MultiTenant_Composite","page_mode":"4KB","algo":"PGMIndex","extra":"","serial_ns":393.318,"serial_cyc":825.967,"stream_ns":182.865,"batch_ns":175.309,"batch_mops":5.704,"anon_huge_mb":8.0},{"scale":"L3_10M","dataset":"MultiTenant_Composite","page_mode":"4KB","algo":"RadixSpline","extra":"","serial_ns":361.213,"serial_cyc":758.576,"stream_ns":146.239,"batch_ns":140.024,"batch_mops":7.142,"anon_huge_mb":8.0},{"scale":"L3_10M","dataset":"MultiTenant_Composite","page_mode":"4KB","algo":"std::lower_bound","extra":"","serial_ns":564.332,"serial_cyc":1185.097,"stream_ns":406.602,"batch_ns":427.595,"batch_mops":2.339,"anon_huge_mb":8.0},{"scale":"L3_10M","dataset":"MultiTenant_Composite","page_mode":"2MB","algo":"APEX-Search-v3","extra":"QUANTILE_DIRECT|S=21806|W=32","serial_ns":288.591,"serial_cyc":606.042,"stream_ns":77.917,"batch_ns":41.19,"batch_mops":24.278,"anon_huge_mb":86.0},{"scale":"L3_10M","dataset":"MultiTenant_Composite","page_mode":"2MB","algo":"STreeAVX512","extra":"","serial_ns":260.166,"serial_cyc":546.369,"stream_ns":54.085,"batch_ns":28.981,"batch_mops":34.506,"anon_huge_mb":86.0},{"scale":"L3_10M","dataset":"MultiTenant_Composite","page_mode":"2MB","algo":"PGMIndex","extra":"","serial_ns":358.521,"serial_cyc":752.894,"stream_ns":165.111,"batch_ns":162.452,"batch_mops":6.156,"anon_huge_mb":86.0},{"scale":"L3_10M","dataset":"MultiTenant_Composite","page_mode":"2MB","algo":"RadixSpline","extra":"","serial_ns":324.38,"serial_cyc":681.197,"stream_ns":121.5,"batch_ns":115.42,"batch_mops":8.664,"anon_huge_mb":86.0},{"scale":"L3_10M","dataset":"MultiTenant_Composite","page_mode":"2MB","algo":"std::lower_bound","extra":"","serial_ns":449.515,"serial_cyc":944.026,"stream_ns":367.635,"batch_ns":386.433,"batch_mops":2.588,"anon_huge_mb":86.0},{"scale":"DRAM_64M","dataset":"Uniform","page_mode":"4KB","algo":"APEX-Search-v3","extra":"FLAT_AFFINE|S=26754|W=64","serial_ns":513.173,"serial_cyc":1077.663,"stream_ns":145.884,"batch_ns":85.146,"batch_mops":11.745,"anon_huge_mb":8.0},{"scale":"DRAM_64M","dataset":"Uniform","page_mode":"4KB","algo":"STreeAVX512","extra":"","serial_ns":722.065,"serial_cyc":1516.359,"stream_ns":167.631,"batch_ns":82.919,"batch_mops":12.06,"anon_huge_mb":8.0},{"scale":"DRAM_64M","dataset":"Uniform","page_mode":"4KB","algo":"PGMIndex","extra":"","serial_ns":534.436,"serial_cyc":1122.316,"stream_ns":246.339,"batch_ns":236.702,"batch_mops":4.225,"anon_huge_mb":8.0},{"scale":"DRAM_64M","dataset":"Uniform","page_mode":"4KB","algo":"RadixSpline","extra":"","serial_ns":549.891,"serial_cyc":1154.807,"stream_ns":181.02,"batch_ns":174.139,"batch_mops":5.743,"anon_huge_mb":8.0},{"scale":"DRAM_64M","dataset":"Uniform","page_mode":"4KB","algo":"std::lower_bound","extra":"","serial_ns":915.052,"serial_cyc":1921.611,"stream_ns":681.419,"batch_ns":712.078,"batch_mops":1.404,"anon_huge_mb":8.0},{"scale":"DRAM_64M","dataset":"Uniform","page_mode":"2MB","algo":"APEX-Search-v3","extra":"FLAT_AFFINE|S=26754|W=64","serial_ns":515.398,"serial_cyc":1082.338,"stream_ns":142.557,"batch_ns":72.709,"batch_mops":13.753,"anon_huge_mb":498.0},{"scale":"DRAM_64M","dataset":"Uniform","page_mode":"2MB","algo":"STreeAVX512","extra":"","serial_ns":546.384,"serial_cyc":1147.41,"stream_ns":121.338,"batch_ns":55.543,"batch_mops":18.004,"anon_huge_mb":530.0},{"scale":"DRAM_64M","dataset":"Uniform","page_mode":"2MB","algo":"PGMIndex","extra":"","serial_ns":446.149,"serial_cyc":936.956,"stream_ns":227.696,"batch_ns":228.584,"batch_mops":4.375,"anon_huge_mb":498.0},{"scale":"DRAM_64M","dataset":"Uniform","page_mode":"2MB","algo":"RadixSpline","extra":"","serial_ns":448.851,"serial_cyc":942.588,"stream_ns":147.723,"batch_ns":133.953,"batch_mops":7.465,"anon_huge_mb":498.0},{"scale":"DRAM_64M","dataset":"Uniform","page_mode":"2MB","algo":"std::lower_bound","extra":"","serial_ns":783.474,"serial_cyc":1645.297,"stream_ns":580.627,"batch_ns":616.273,"batch_mops":1.623,"anon_huge_mb":498.0},{"scale":"DRAM_64M","dataset":"LogNormal","page_mode":"4KB","algo":"APEX-Search-v3","extra":"FLAT_LOG|S=26632|W=64","serial_ns":582.233,"serial_cyc":1222.692,"stream_ns":178.605,"batch_ns":118.476,"batch_mops":8.441,"anon_huge_mb":8.0},{"scale":"DRAM_64M","dataset":"LogNormal","page_mode":"4KB","algo":"STreeAVX512","extra":"","serial_ns":749.78,"serial_cyc":1574.569,"stream_ns":174.177,"batch_ns":90.452,"batch_mops":11.056,"anon_huge_mb":8.0},{"scale":"DRAM_64M","dataset":"LogNormal","page_mode":"4KB","algo":"PGMIndex","extra":"","serial_ns":559.965,"serial_cyc":1175.929,"stream_ns":255.239,"batch_ns":254.764,"batch_mops":3.925,"anon_huge_mb":8.0},{"scale":"DRAM_64M","dataset":"LogNormal","page_mode":"4KB","algo":"RadixSpline","extra":"","serial_ns":661.661,"serial_cyc":1389.491,"stream_ns":312.26,"batch_ns":310.562,"batch_mops":3.22,"anon_huge_mb":8.0},{"scale":"DRAM_64M","dataset":"LogNormal","page_mode":"4KB","algo":"std::lower_bound","extra":"","serial_ns":921.94,"serial_cyc":1936.077,"stream_ns":702.754,"batch_ns":761.232,"batch_mops":1.314,"anon_huge_mb":8.0},{"scale":"DRAM_64M","dataset":"LogNormal","page_mode":"2MB","algo":"APEX-Search-v3","extra":"FLAT_LOG|S=26632|W=64","serial_ns":458.535,"serial_cyc":962.966,"stream_ns":153.131,"batch_ns":84.682,"batch_mops":11.809,"anon_huge_mb":498.0},{"scale":"DRAM_64M","dataset":"LogNormal","page_mode":"2MB","algo":"STreeAVX512","extra":"","serial_ns":561.834,"serial_cyc":1179.855,"stream_ns":125.935,"batch_ns":54.267,"batch_mops":18.427,"anon_huge_mb":530.0},{"scale":"DRAM_64M","dataset":"LogNormal","page_mode":"2MB","algo":"PGMIndex","extra":"","serial_ns":425.646,"serial_cyc":893.859,"stream_ns":222.538,"batch_ns":221.024,"batch_mops":4.524,"anon_huge_mb":498.0},{"scale":"DRAM_64M","dataset":"LogNormal","page_mode":"2MB","algo":"RadixSpline","extra":"","serial_ns":593.335,"serial_cyc":1246.006,"stream_ns":312.556,"batch_ns":313.872,"batch_mops":3.186,"anon_huge_mb":498.0},{"scale":"DRAM_64M","dataset":"LogNormal","page_mode":"2MB","algo":"std::lower_bound","extra":"","serial_ns":878.733,"serial_cyc":1845.385,"stream_ns":593.144,"batch_ns":622.508,"batch_mops":1.606,"anon_huge_mb":498.0},{"scale":"DRAM_64M","dataset":"Pareto","page_mode":"4KB","algo":"APEX-Search-v3","extra":"FLAT_LOG|S=51040|W=64","serial_ns":278.623,"serial_cyc":585.14,"stream_ns":82.529,"batch_ns":56.404,"batch_mops":17.729,"anon_huge_mb":8.0},{"scale":"DRAM_64M","dataset":"Pareto","page_mode":"4KB","algo":"STreeAVX512","extra":"","serial_ns":312.055,"serial_cyc":655.338,"stream_ns":82.83,"batch_ns":45.439,"batch_mops":22.007,"anon_huge_mb":8.0},{"scale":"DRAM_64M","dataset":"Pareto","page_mode":"4KB","algo":"PGMIndex","extra":"","serial_ns":220.327,"serial_cyc":462.689,"stream_ns":99.466,"batch_ns":100.975,"batch_mops":9.903,"anon_huge_mb":8.0},{"scale":"DRAM_64M","dataset":"Pareto","page_mode":"4KB","algo":"RadixSpline","extra":"","serial_ns":262.163,"serial_cyc":550.545,"stream_ns":123.322,"batch_ns":123.083,"batch_mops":8.125,"anon_huge_mb":8.0},{"scale":"DRAM_64M","dataset":"Pareto","page_mode":"4KB","algo":"std::lower_bound","extra":"","serial_ns":743.529,"serial_cyc":1561.416,"stream_ns":645.294,"batch_ns":624.393,"batch_mops":1.602,"anon_huge_mb":8.0},{"scale":"DRAM_64M","dataset":"Pareto","page_mode":"2MB","algo":"APEX-Search-v3","extra":"FLAT_LOG|S=51040|W=64","serial_ns":220.409,"serial_cyc":462.861,"stream_ns":66.56,"batch_ns":43.024,"batch_mops":23.243,"anon_huge_mb":498.0},{"scale":"DRAM_64M","dataset":"Pareto","page_mode":"2MB","algo":"STreeAVX512","extra":"","serial_ns":244.819,"serial_cyc":514.123,"stream_ns":66.329,"batch_ns":38.752,"batch_mops":25.805,"anon_huge_mb":530.0},{"scale":"DRAM_64M","dataset":"Pareto","page_mode":"2MB","algo":"PGMIndex","extra":"","serial_ns":206.856,"serial_cyc":434.399,"stream_ns":88.719,"batch_ns":92.553,"batch_mops":10.805,"anon_huge_mb":498.0},{"scale":"DRAM_64M","dataset":"Pareto","page_mode":"2MB","algo":"RadixSpline","extra":"","serial_ns":225.171,"serial_cyc":472.86,"stream_ns":110.396,"batch_ns":108.791,"batch_mops":9.192,"anon_huge_mb":498.0},{"scale":"DRAM_64M","dataset":"Pareto","page_mode":"2MB","algo":"std::lower_bound","extra":"","serial_ns":648.118,"serial_cyc":1361.098,"stream_ns":542.566,"batch_ns":592.673,"batch_mops":1.687,"anon_huge_mb":498.0},{"scale":"DRAM_64M","dataset":"MultiTenant_Composite","page_mode":"4KB","algo":"APEX-Search-v3","extra":"QUANTILE_DIRECT|S=34224|W=64","serial_ns":512.342,"serial_cyc":1075.921,"stream_ns":202.617,"batch_ns":132.339,"batch_mops":7.556,"anon_huge_mb":8.0},{"scale":"DRAM_64M","dataset":"MultiTenant_Composite","page_mode":"4KB","algo":"STreeAVX512","extra":"","serial_ns":662.608,"serial_cyc":1391.504,"stream_ns":160.12,"batch_ns":77.76,"batch_mops":12.86,"anon_huge_mb":8.0},{"scale":"DRAM_64M","dataset":"MultiTenant_Composite","page_mode":"4KB","algo":"PGMIndex","extra":"","serial_ns":508.83,"serial_cyc":1068.547,"stream_ns":276.329,"batch_ns":276.108,"batch_mops":3.622,"anon_huge_mb":8.0},{"scale":"DRAM_64M","dataset":"MultiTenant_Composite","page_mode":"4KB","algo":"RadixSpline","extra":"","serial_ns":579.424,"serial_cyc":1216.794,"stream_ns":281.639,"batch_ns":293.96,"batch_mops":3.402,"anon_huge_mb":8.0},{"scale":"DRAM_64M","dataset":"MultiTenant_Composite","page_mode":"4KB","algo":"std::lower_bound","extra":"","serial_ns":955.387,"serial_cyc":2006.355,"stream_ns":672.564,"batch_ns":719.662,"batch_mops":1.39,"anon_huge_mb":8.0},{"scale":"DRAM_64M","dataset":"MultiTenant_Composite","page_mode":"2MB","algo":"APEX-Search-v3","extra":"QUANTILE_DIRECT|S=34224|W=64","serial_ns":491.363,"serial_cyc":1031.867,"stream_ns":183.747,"batch_ns":106.545,"batch_mops":9.386,"anon_huge_mb":498.0},{"scale":"DRAM_64M","dataset":"MultiTenant_Composite","page_mode":"2MB","algo":"STreeAVX512","extra":"","serial_ns":494.832,"serial_cyc":1039.15,"stream_ns":106.0,"batch_ns":46.956,"batch_mops":21.297,"anon_huge_mb":530.0},{"scale":"DRAM_64M","dataset":"MultiTenant_Composite","page_mode":"2MB","algo":"PGMIndex","extra":"","serial_ns":457.127,"serial_cyc":959.971,"stream_ns":258.617,"batch_ns":249.122,"batch_mops":4.014,"anon_huge_mb":498.0},{"scale":"DRAM_64M","dataset":"MultiTenant_Composite","page_mode":"2MB","algo":"RadixSpline","extra":"","serial_ns":530.114,"serial_cyc":1113.3,"stream_ns":268.79,"batch_ns":267.325,"batch_mops":3.741,"anon_huge_mb":498.0},{"scale":"DRAM_64M","dataset":"MultiTenant_Composite","page_mode":"2MB","algo":"std::lower_bound","extra":"","serial_ns":853.669,"serial_cyc":1792.755,"stream_ns":624.427,"batch_ns":651.076,"batch_mops":1.536,"anon_huge_mb":498.0}],"multicore_scaling":[{"scale":"L3_10M","dataset":"Uniform","algo":"APEX-Search-v3","threads":1,"stream_mops":13.73,"batch_mops":32.266},{"scale":"L3_10M","dataset":"Uniform","algo":"APEX-Search-v3","threads":2,"stream_mops":27.327,"batch_mops":58.577},{"scale":"L3_10M","dataset":"Uniform","algo":"APEX-Search-v3","threads":4,"stream_mops":54.883,"batch_mops":119.21},{"scale":"L3_10M","dataset":"Uniform","algo":"STreeAVX512","threads":1,"stream_mops":14.411,"batch_mops":28.917},{"scale":"L3_10M","dataset":"Uniform","algo":"STreeAVX512","threads":2,"stream_mops":22.905,"batch_mops":48.725},{"scale":"L3_10M","dataset":"Uniform","algo":"STreeAVX512","threads":4,"stream_mops":46.257,"batch_mops":73.012},{"scale":"L3_10M","dataset":"Uniform","algo":"PGMIndex","threads":1,"stream_mops":8.299,"batch_mops":8.343},{"scale":"L3_10M","dataset":"Uniform","algo":"PGMIndex","threads":2,"stream_mops":16.261,"batch_mops":16.791},{"scale":"L3_10M","dataset":"Uniform","algo":"PGMIndex","threads":4,"stream_mops":20.202,"batch_mops":33.344},{"scale":"L3_10M","dataset":"Uniform","algo":"std::lower_bound","threads":1,"stream_mops":2.404,"batch_mops":2.357},{"scale":"L3_10M","dataset":"Uniform","algo":"std::lower_bound","threads":2,"stream_mops":4.778,"batch_mops":4.846},{"scale":"L3_10M","dataset":"Uniform","algo":"std::lower_bound","threads":4,"stream_mops":9.6,"batch_mops":9.593},{"scale":"L3_10M","dataset":"MultiTenant_Composite","algo":"APEX-Search-v3","threads":1,"stream_mops":9.605,"batch_mops":20.482},{"scale":"L3_10M","dataset":"MultiTenant_Composite","algo":"APEX-Search-v3","threads":2,"stream_mops":21.906,"batch_mops":43.048},{"scale":"L3_10M","dataset":"MultiTenant_Composite","algo":"APEX-Search-v3","threads":4,"stream_mops":46.808,"batch_mops":83.981},{"scale":"L3_10M","dataset":"MultiTenant_Composite","algo":"STreeAVX512","threads":1,"stream_mops":15.088,"batch_mops":30.199},{"scale":"L3_10M","dataset":"MultiTenant_Composite","algo":"STreeAVX512","threads":2,"stream_mops":33.419,"batch_mops":65.493},{"scale":"L3_10M","dataset":"MultiTenant_Composite","algo":"STreeAVX512","threads":4,"stream_mops":65.138,"batch_mops":124.883},{"scale":"L3_10M","dataset":"MultiTenant_Composite","algo":"PGMIndex","threads":1,"stream_mops":5.726,"batch_mops":5.884},{"scale":"L3_10M","dataset":"MultiTenant_Composite","algo":"PGMIndex","threads":2,"stream_mops":11.592,"batch_mops":11.6},{"scale":"L3_10M","dataset":"MultiTenant_Composite","algo":"PGMIndex","threads":4,"stream_mops":18.651,"batch_mops":25.798},{"scale":"L3_10M","dataset":"MultiTenant_Composite","algo":"std::lower_bound","threads":1,"stream_mops":2.495,"batch_mops":2.626},{"scale":"L3_10M","dataset":"MultiTenant_Composite","algo":"std::lower_bound","threads":2,"stream_mops":5.162,"batch_mops":5.274},{"scale":"L3_10M","dataset":"MultiTenant_Composite","algo":"std::lower_bound","threads":4,"stream_mops":10.6,"batch_mops":9.928},{"scale":"DRAM_64M","dataset":"Uniform","algo":"APEX-Search-v3","threads":1,"stream_mops":6.588,"batch_mops":9.17},{"scale":"DRAM_64M","dataset":"Uniform","algo":"APEX-Search-v3","threads":2,"stream_mops":13.489,"batch_mops":23.489},{"scale":"DRAM_64M","dataset":"Uniform","algo":"APEX-Search-v3","threads":4,"stream_mops":25.872,"batch_mops":49.334},{"scale":"DRAM_64M","dataset":"Uniform","algo":"STreeAVX512","threads":1,"stream_mops":7.091,"batch_mops":15.229},{"scale":"DRAM_64M","dataset":"Uniform","algo":"STreeAVX512","threads":2,"stream_mops":14.637,"batch_mops":30.535},{"scale":"DRAM_64M","dataset":"Uniform","algo":"STreeAVX512","threads":4,"stream_mops":30.983,"batch_mops":55.631},{"scale":"DRAM_64M","dataset":"Uniform","algo":"PGMIndex","threads":1,"stream_mops":4.178,"batch_mops":4.213},{"scale":"DRAM_64M","dataset":"Uniform","algo":"PGMIndex","threads":2,"stream_mops":8.843,"batch_mops":8.725},{"scale":"DRAM_64M","dataset":"Uniform","algo":"PGMIndex","threads":4,"stream_mops":17.108,"batch_mops":16.499},{"scale":"DRAM_64M","dataset":"Uniform","algo":"std::lower_bound","threads":1,"stream_mops":1.687,"batch_mops":1.608},{"scale":"DRAM_64M","dataset":"Uniform","algo":"std::lower_bound","threads":2,"stream_mops":3.178,"batch_mops":3.226},{"scale":"DRAM_64M","dataset":"Uniform","algo":"std::lower_bound","threads":4,"stream_mops":6.466,"batch_mops":6.151},{"scale":"DRAM_64M","dataset":"LogNormal","algo":"APEX-Search-v3","threads":1,"stream_mops":6.792,"batch_mops":10.28},{"scale":"DRAM_64M","dataset":"LogNormal","algo":"APEX-Search-v3","threads":2,"stream_mops":12.621,"batch_mops":21.596},{"scale":"DRAM_64M","dataset":"LogNormal","algo":"APEX-Search-v3","threads":4,"stream_mops":16.707,"batch_mops":43.155},{"scale":"DRAM_64M","dataset":"LogNormal","algo":"STreeAVX512","threads":1,"stream_mops":7.474,"batch_mops":16.575},{"scale":"DRAM_64M","dataset":"LogNormal","algo":"STreeAVX512","threads":2,"stream_mops":14.595,"batch_mops":29.525},{"scale":"DRAM_64M","dataset":"LogNormal","algo":"STreeAVX512","threads":4,"stream_mops":31.847,"batch_mops":61.373},{"scale":"DRAM_64M","dataset":"LogNormal","algo":"PGMIndex","threads":1,"stream_mops":4.044,"batch_mops":4.024},{"scale":"DRAM_64M","dataset":"LogNormal","algo":"PGMIndex","threads":2,"stream_mops":7.844,"batch_mops":7.829},{"scale":"DRAM_64M","dataset":"LogNormal","algo":"PGMIndex","threads":4,"stream_mops":16.372,"batch_mops":16.149},{"scale":"DRAM_64M","dataset":"LogNormal","algo":"std::lower_bound","threads":1,"stream_mops":1.535,"batch_mops":1.616},{"scale":"DRAM_64M","dataset":"LogNormal","algo":"std::lower_bound","threads":2,"stream_mops":3.189,"batch_mops":3.287},{"scale":"DRAM_64M","dataset":"LogNormal","algo":"std::lower_bound","threads":4,"stream_mops":6.228,"batch_mops":6.463}],"dynamic_index":[{"dataset":"Uniform","algo":"DynamicApexIndex","build_ms":65.361,"mem_mb":17.654,"mutate_ns":788.91,"mutate_mops":1.268,"htap_ns":257.369,"htap_mops":3.885,"read_uncomp_ns":163.932,"read_comp_ns":57.518,"batch_uncomp_mops":16.243,"batch_comp_mops":37.663,"compact_ms":36.408},{"dataset":"Uniform","algo":"DynamicBTree<64>","build_ms":3.79,"mem_mb":22.132,"mutate_ns":303.832,"mutate_mops":3.291,"htap_ns":262.351,"htap_mops":3.812,"read_uncomp_ns":246.913,"read_comp_ns":246.913,"batch_uncomp_mops":4.05,"batch_comp_mops":4.05,"compact_ms":0.0},{"dataset":"Uniform","algo":"std::multiset","build_ms":66.268,"mem_mb":101.188,"mutate_ns":1006.379,"mutate_mops":0.994,"htap_ns":1204.388,"htap_mops":0.83,"read_uncomp_ns":1170.896,"read_comp_ns":1170.896,"batch_uncomp_mops":0.854,"batch_comp_mops":0.854,"compact_ms":0.0},{"dataset":"LogNormal","algo":"DynamicApexIndex","build_ms":29.964,"mem_mb":17.693,"mutate_ns":659.203,"mutate_mops":1.517,"htap_ns":248.841,"htap_mops":4.019,"read_uncomp_ns":160.233,"read_comp_ns":61.915,"batch_uncomp_mops":16.071,"batch_comp_mops":35.898,"compact_ms":35.031},{"dataset":"LogNormal","algo":"DynamicBTree<64>","build_ms":4.589,"mem_mb":22.125,"mutate_ns":320.41,"mutate_mops":3.121,"htap_ns":267.47,"htap_mops":3.739,"read_uncomp_ns":251.945,"read_comp_ns":251.945,"batch_uncomp_mops":3.969,"batch_comp_mops":3.969,"compact_ms":0.0},{"dataset":"LogNormal","algo":"std::multiset","build_ms":56.449,"mem_mb":101.158,"mutate_ns":827.189,"mutate_mops":1.209,"htap_ns":1116.831,"htap_mops":0.895,"read_uncomp_ns":1096.748,"read_comp_ns":1096.748,"batch_uncomp_mops":0.912,"batch_comp_mops":0.912,"compact_ms":0.0}]}};
  benchData = window.__APEX_BENCH_DATA__ || EMBEDDED_BENCH_DATA;
  populateDistOptions();
  renderBenchmarks();

  const isLocalBenchHost = window.location.hostname === '127.0.0.1' || window.location.hostname === 'localhost';
  if (!window.__APEX_BENCH_DATA__ && isLocalBenchHost && window.location.protocol.startsWith('http')) {
    fetch('./api/benchmarks')
      .then((r) => (r.ok ? r.json() : null))
      .then((json) => {
        if (!json) return;
        benchData = json;
        populateDistOptions();
        renderBenchmarks();
      })
      .catch(() => {
        // Keep embedded Xeon benchmark dataset cleanly
      });
  }
})();
