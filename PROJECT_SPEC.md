# Specificații Proiect: Sistem Distribuit de Coordonare a Modelelor AI Generative (C++20)

## 1. Context și Mediu de Dezvoltare
* **Limbaj & Standard:** C++20 (`-std=c++20`)
* **Sistem de operare țintă:** Debian Linux (GCC 12+ sau Clang 15+)
* **Build system:** CMake (≥ 3.22) + Ninja
* **Transport rețea:** TCP cu framing length-prefixed, implementat prin **Standalone Asio** (header-only)
* **Serializare:** `nlohmann/json` (header-only)
* **Testare & Verificare:** GoogleTest + AddressSanitizer (`-fsanitize=address,undefined`) + ThreadSanitizer (`-fsanitize=thread`)

---

## 2. Maparea Cerințelor Academice (T1–T5)

| Temă | Cerință | Implementare concretă în proiect |
| :--- | :--- | :--- |
| **T1. Paradigme avansate** | Interfețe, polimorfism, generice, lambda, Stream API | Interfață abstractă `IAIModel`, `std::unique_ptr`/`std::shared_ptr`, `template` + C++20 `concepts`, expresii lambda, **`std::ranges` & `std::views`** pentru filtrarea/scoring-ul răspunsurilor AI |
| **T2. Concurență & asincronism** | Thread pool, sincronizare, colecții concurente, `CompletableFuture` | `ThreadSafeQueue<T>` (bounded, cu backpressure și shutdown curat), `ThreadPool` cu `std::jthread`, `std::mutex`, `std::condition_variable`, `std::atomic`, `std::future`/`std::promise` + utilitar asincron `when_all` pentru fan-out paralel fără deadlock |
| **T3. Client–Server & distribuit** | Server coordonator, ≥3 clienți simultani, ≥3 noduri de procesare | Executabil `coordinator_server`, executabil `client` (rulat în ≥3 instanțe concurente cu parametri CLI diferiți), executabil `worker_node` (rulat în ≥3 instanțe pe porturi TCP diferite) |
| **T4. Metaprogramare & dinamism** | Instanțiere dinamică adaptoare + proxy dinamic de monitorizare | **Self-Registering Factory** (`AdapterRegistry` + `AutoRegister<T>`) alimentat din `config/models.json` + **Template Proxy** (`MonitoringProxy<ModelT>` constrâns prin `concepts`, cu interceptor variadic pentru măsurare latență, logging și metrici) |
| **T5. Arhitectură & șabloane** | Arhitectură modulară/multistrat; **Adapter, Strategy, Facade** (obligatorii) + bonus | Separare pe biblioteci CMake (`core`, `network`, `concurrency`, `adapters`, `patterns`) + **Adapter**, **Strategy**, **Facade**, **Proxy**, **Factory**, **Observer** |

---

## 3. Arhitectura Sistemului

```text
[Client 1]   [Client 2]   [Client 3]   (același executabil `client`, CLI diferit)
     \            |            /
      +-----------+-----------+  TCP (4-byte length prefix + JSON)
                  v
+----------------------------------------------------------------------+
|                   COORDINATOR SERVER (`coordinator_server`)          |
|                                                                      |
|  [1. Network Layer]       TcpServer (Asio) - conexiuni persistente   |
|           |               Parsează cereri + rutare admin (METRICS)   |
|           v                                                          |
|  [2. Concurrency Layer]   ThreadSafeQueue<PendingTask> (bounded)     |
|           |               + Worker ThreadPool (`std::jthread`)       |
|           v                                                          |
|  [3. Facade Layer]        AICoordinatorFacade  [FACADE]              |
|           |                                                          |
|           +---> RoutingStrategy                [STRATEGY]            |
|           |     - RoundRobinStrategy                                 |
|           |     - FailoverStrategy                                   |
|           |     - BroadcastBestStrategy (`std::ranges` + `when_all`) |
|           |                                                          |
|           +---> AdapterRegistry (JSON config)  [FACTORY / T4]        |
|           |     Instanțiază dinamic și învelește în:                 |
|           |     MonitoringProxy<ModelT>        [PROXY / T4]          |
|           |       +--> MetricsCollector/Logger [OBSERVER]            |
|           v                                                          |
|  [4. Adapters Layer]      Implementări `IAIModel`  [ADAPTER]         |
|     - OpenAIStyleAdapter  (TCP JSON tip messages)                    |
|     - DelimitedTextAdapter (TCP text delimitat cu `|`)               |
|     - CompactJsonAdapter  (TCP JSON compact proprietar)              |
+----------------------------------------------------------------------+
         |                        |                        |  TCP
         v                        v                        v
 [Worker Node 1 :9001]    [Worker Node 2 :9002]    [Worker Node 3 :9003]
 (openai, rapid, stabil)  (text, lent, precis)     (compact, instabil)
```

---

## 4. Specificații Protocol TCP

### 4.1 Framing (Client ↔ Coordonator și Coordonator ↔ Noduri JSON)
Fiecare mesaj TCP are formatul:
```text
[ 4 octeți: uint32_t payload_length (Big-Endian / htonl) ][ N octeți: payload UTF-8 ]
```
* **Limită maximă frame:** `1 MiB` (`1048576` octeți) — protecție contra alocărilor abuzive/corupției de stream.
* **Timeout-uri obligatorii:** `connect_timeout` (ex: `500 ms`), `io_timeout` per cerere (configurabil din request, implicit `2000 ms`).

### 4.2 Mesaje Client ↔ Coordonator (JSON)
* **Cerere inferență (`GENERATE`):**
```json
{
  "type": "GENERATE",
  "request_id": "c1-0001",
  "client_id": "client_1",
  "strategy": "broadcast_best",
  "prompt": "Explică RAII în C++20",
  "timeout_ms": 2000
}
```
* **Răspuns inferență:**
```json
{
  "request_id": "c1-0001",
  "status": "OK",
  "model_used": "node_accurate",
  "strategy_used": "broadcast_best",
  "latency_ms": 412,
  "quality_score": 0.95,
  "output": "RAII (Resource Acquisition Is Initialization)...",
  "error": ""
}
```
* **Valori `status`:** `"OK"`, `"ERROR"`, `"TIMEOUT"`, `"OVERLOADED"`.
* **Cerere administrare/metrici (`METRICS`):**
```json
{ "type": "METRICS", "request_id": "admin-1" }
```
Returnează JSON cu metricile agregate din `MonitoringProxy` (apeluri totale/nod, succese, erori, latență medie și p95, dimensiune curentă a cozii).

### 4.3 Protocoale intenționat distincte spre cele 3 Noduri AI (justificare Adapter)
1. **Nod 1 (`openai`, port `9001`)** — Length-prefixed JSON:
   * Req: `{"messages":[{"role":"user","content":"..."}],"max_tokens":256}`
   * Res: `{"choices":[{"text":"...","confidence":0.78}]}`
2. **Nod 2 (`text`, port `9002`)** — Text delimitat cu `\n` (fără length-prefix, newline-framed):
   * Req: `GEN|id=c1-0001|prompt=Explică RAII\n` (newline-urile din prompt escapate ca `\n`)
   * Res: `OK|score=0.95|text=...\n` sau `ERR|code=503|msg=...\n`
3. **Nod 3 (`compact`, port `9003`)** — Length-prefixed JSON compact:
   * Req: `{"q":"...","p":1}`
   * Res: `{"ans":"...","sc":0.85,"ec":0}`

---

## 5. Structura Directoarelor

```text
ai-coordinator-cpp/
├── CMakeLists.txt
├── CMakePresets.json
├── PROJECT_SPEC.md
├── config/
│   └── models.json
├── scripts/
│   └── run_demo.sh
├── include/
│   ├── core/
│   │   ├── types.hpp              # AIRequest, AIResponse, ModelConfig, ModelMetadata
│   │   ├── i_ai_model.hpp         # Interfața comună IAIModel
│   │   └── concepts.hpp           # C++20 concepts (AIModelLike, ScoringCallable etc.)
│   ├── network/
│   │   ├── tcp_framing.hpp        # send_frame, recv_frame, readline cu timeout (Asio)
│   │   └── tcp_client.hpp         # Client TCP sincron cu timeout pentru adaptoare & CLI
│   ├── concurrency/
│   │   ├── thread_safe_queue.hpp  # Bounded queue cu mutex, cv, shutdown, backpressure
│   │   ├── thread_pool.hpp        # ThreadPool bazat pe std::jthread + std::future
│   │   └── async_fanout.hpp       # Utilitar when_all (pool dedicat anti-deadlock)
│   ├── metaprogramming/
│   │   ├── monitoring_proxy.hpp   # MonitoringProxy<ModelT> + interceptor variadic
│   │   └── adapter_registry.hpp   # Self-Registering Factory + AutoRegister<T>
│   ├── patterns/
│   │   ├── observer.hpp           # IMetricsObserver, MetricsCollector, ConsoleLogger
│   │   ├── routing_strategy.hpp   # IRoutingStrategy + RoundRobin, Failover, BroadcastBest
│   │   └── coordinator_facade.hpp # AICoordinatorFacade
│   └── adapters/
│       ├── openai_adapter.hpp
│       ├── delimited_text_adapter.hpp
│       └── compact_json_adapter.hpp
├── src/
│   ├── core/
│   ├── network/
│   ├── concurrency/
│   ├── patterns/
│   ├── adapters/
│   ├── coordinator/
│   │   ├── tcp_server.hpp
│   │   ├── tcp_server.cpp
│   │   └── main.cpp
│   ├── worker_node/
│   │   └── main.cpp
│   └── client/
│       └── main.cpp
└── tests/
    ├── test_framing.cpp
    ├── test_metaprogramming.cpp
    ├── test_concurrency.cpp
    ├── test_patterns.cpp
    └── test_e2e_integration.cpp
```

---

## 6. Plan de Dezvoltare pe Faze

### Faza 0: Configurare Mediu & Schelet Proiect (Debian Linux)
**Obiectiv:** Mediu reproductibil, build curat cu C++20, dependențe configurate și sanitizer-e active.
* **Sarcini:**
  1. Verificare/instalare pachete Debian: `build-essential`, `cmake`, `ninja-build`, `git`, `gdb`, `pkg-config`, `clang-format`.
  2. Creare `CMakeLists.txt` principal cu `FetchContent` pentru:
     * `asio` (Standalone Asio, `ASIO_STANDALONE`)
     * `nlohmann/json`
     * `googletest`
  3. Creare `CMakePresets.json` cu profile: `debug`, `release`, `asan` (`-fsanitize=address,undefined`), `tsan` (`-fsanitize=thread`).
  4. Activare warning-uri stricte: `-Wall -Wextra -Wpedantic`.
  5. Creare structură de directoare, `config/models.json` inițial și un test dummy GoogleTest.
* **Criteriu de validare (DoD):** `cmake --preset debug && cmake --build --preset debug && ctest --preset debug` trece cu `0` erori și `0` warning-uri.

---

### Faza 1: Nucleu Domeniu (`core`) & Strat Transport TCP (`network`)
**Obiectiv:** Definirea contractelor de date, a interfeței comune (T1) și a comunicației TCP robuste.
* **Sarcini:**
  1. Definire structuri de date (`AIRequest`, `AIResponse`, `ModelMetadata`, `NodeConfig`) + serializare/deserializare JSON (`to_json`/`from_json`).
  2. Definire `IAIModel` (interfață pur abstractă) și `concepts.hpp` (`AIModelLike`, `ResponseScorer`).
  3. Implementare `tcp_framing` peste Standalone Asio:
     * `write_length_prefixed` / `read_length_prefixed` (cu verificare `MAX_FRAME_SIZE`).
     * `write_line` / `read_line` (pentru protocolul text al Nodului 2).
     * Suport strict pentru timeout pe `connect`, `read` și `write` (folosind `asio::steady_timer` + anulare socket).
  4. Teste unitare (`test_framing.cpp`): mesaje fragmentate, payload-uri cu caractere `\n`/UTF-8, limită dimensiune depășită, timeout la conectare/citire.
* **Criteriu de validare (DoD):** Toate testele de framing și timeout trec sub profilul `asan`.

---

### Faza 2: Noduri de Procesare (`worker_node`) & Adaptoare AI (`adapters`)
**Obiectiv:** Sistem funcțional de 3 servicii AI distribuite cu protocoale eterogene și șablonul **Adapter** (T1, T3, T5).
* **Sarcini:**
  1. Implementare executabil `worker_node` configurabil prin CLI:
     * `--port <int> --name <str> --protocol <openai|text|compact> --latency-ms <int> --jitter-ms <int> --quality <0..1> --fail-rate <0..1>`
     * Acceptă conexiuni TCP concurente și simulează procesarea generativă (latență + răspuns determinist/contextual + erori simulate conform `fail-rate`).
  2. Implementare cele 3 adaptoare concrete care moștenesc `IAIModel`:
     * `OpenAIStyleAdapter`
     * `DelimitedTextAdapter`
     * `CompactJsonAdapter`
  3. Teste de integrare locală: pornire 3 noduri pe porturi efemere și apelarea lor uniformă prin pointeri `IAIModel*`.
* **Criteriu de validare (DoD):** Toate cele 3 adaptoare comunică corect cu nodurile corespunzătoare și gestionează curat refuzul de conexiune / timeout-ul.

---

### Faza 3: Metaprogramare, Factory, Template Proxy & Observabilitate (`metaprogramming`, `patterns`)
**Obiectiv:** Acoperirea integrală a cerinței **T4** + șabloanele **Factory**, **Proxy**, **Observer**.
* **Sarcini:**
  1. Implementare `IMetricsObserver`, `MetricsCollector` (thread-safe cu `std::atomic` / `std::mutex`, calculează count, erori, latență medie și p95) și `ConsoleLoggerObserver`.
  2. Implementare `MonitoringProxy<ModelT>`:
     * Constrâns prin `template <AIModelLike ModelT>`.
     * Interceptor variadic (`invoke_monitored`) care măsoară durata cu `std::chrono::steady_clock`, prinde excepții, actualizează `MetricsCollector` și notifică observatorii.
  3. Implementare `AdapterRegistry` (Self-Registering Factory):
     * Template `AutoRegister<AdapterT>` care înregistrează creatorul la pornire; creatorul instanțiază `MonitoringProxy<AdapterT>` automat, fără cuplare directă cu serverul.
  4. Loader pentru `config/models.json` care construiește dinamic lista de instanțe `std::shared_ptr<IAIModel>`.
  5. Teste unitare (`test_metaprogramming.cpp`): instanțiere după nume din JSON, eroare controlată pentru tip necunoscut, verificare metrici înregistrate de Proxy.
* **Criteriu de validare (DoD):** Adăugarea/dezactivarea unui nod în `models.json` modifică pool-ul de modele fără recompilare; Proxy-ul capturează 100% din apeluri și erori.

---

### Faza 4: Motorul de Concurență (`concurrency`)
**Obiectiv:** Acoperirea integrală a cerinței **T2** fără race conditions și fără deadlock.
* **Sarcini:**
  1. Implementare `ThreadSafeQueue<T>`:
     * Capacitate maximă (`max_size`) pentru backpressure (`try_push` returnează `false` când coada e plină).
     * `pop()` blocant cu `std::condition_variable` și metodă `shutdown()` care deblochează toți consumatorii.
  2. Implementare `ThreadPool`:
     * Folosește `std::jthread`, `ThreadSafeQueue<std::move_only_function<void()>>` (sau wrapper compatibil C++20), metodă generică `submit(Fn&&, Args&&...) -> std::future<R>`.
  3. Implementare `AsyncFanOut` (echivalent `CompletableFuture.allOf` / `when_all`):
     * Folosește un **al doilea `ThreadPool` dedicat operațiilor I/O către noduri**, eliminând riscul de deadlock atunci când workerii principali așteaptă răspunsuri de la mai multe noduri în paralel.
  4. Teste de stres (`test_concurrency.cpp`): mii de task-uri producători/consumatori, testare backpressure și shutdown sub sarcină.
* **Criteriu de validare (DoD):** `test_concurrency` trece curat sub **ThreadSanitizer (`tsan`)** și **AddressSanitizer (`asan`)**.

---

### Faza 5: Strategii de Rutare (`std::ranges`) & Facade (`patterns`)
**Obiectiv:** Finalizarea șabloanelor obligatorii **Strategy** și **Facade** + pipeline funcțional `std::ranges` (T1, T5).
* **Sarcini:**
  1. Implementare `IRoutingStrategy` și 3 strategii concrete:
     * `RoundRobinStrategy` (index atomic lock-free `std::atomic<size_t>`).
     * `FailoverStrategy` (încearcă nodurile în ordine de prioritate până la primul `"OK"`).
     * `BroadcastBestStrategy` (trimite promptul concurent la toate nodurile prin `AsyncFanOut::when_all`, apoi aplică pipeline **`std::views::filter`** pe status `"OK"` + **`std::views::transform`** cu lambda de scor combinat `quality_score - penalty(latency)` + `std::ranges::max_element`).
  2. Implementare `AICoordinatorFacade`:
     * Încarcă modelele din `AdapterRegistry`, menține harta de strategii, expune `submit_async(AIRequest)` (returnează `std::future<AIResponse>` sau status `OVERLOADED` la backpressure) și `get_metrics_json()`.
  3. Teste unitare (`test_patterns.cpp`) cu modele mock (verificare round-robin, fallback la eșec, alegere optimă în broadcast).
* **Criteriu de validare (DoD):** Toate strategiile și comportamentul Facade sunt validate prin teste deterministe.

---

### Faza 6: Server Coordonator & Client CLI (`coordinator`, `client`)
**Obiectiv:** Asamblarea sistemului distribuit complet peste TCP (T3).
* **Sarcini:**
  1. Implementare `coordinator_server`:
     * Citește portul și calea către `config/models.json` din argumente CLI.
     * Acceptă simultan conexiuni TCP persistente de la ≥3 clienți; fiecare conexiune citește frame-uri JSON, trimite cererile `GENERATE` prin `AICoordinatorFacade` (coada concurentă + thread pool) și returnează răspunsul JSON corelat prin `request_id`.
     * Răspunde imediat la mesajele de tip `METRICS`.
     * Gestionează `SIGINT` / `SIGTERM` pentru **graceful shutdown** (oprire acceptare, golire coadă/finalizare task-uri active, închidere fire).
  2. Implementare `client`:
     * Argumente CLI: `--host`, `--port`, `--id <client_name>`, `--strategy <round_robin|failover|broadcast_best>`, `--prompt "..."`, `--count <N>` (batch/benchmark), `--metrics` (interogare raport live).
     * Afișează statistici locale per client (cereri trimise, reușite, eșuate, latență min/avg/max).
* **Criteriu de validare (DoD):** 3+ instanțe `client` rulează simultan împotriva serverului conectat la 3 instanțe `worker_node`, fără pierderi de mesaje sau blocaje.

---

### Faza 7: Testare End-to-End, Evaluare Performanță & Script Demo
**Obiectiv:** Validarea corectitudinii, fiabilității și performanței cerute în obiectivele lucrării.
* **Sarcini:**
  1. Script `scripts/run_demo.sh` care pornește automat cele 3 noduri, serverul coordonator și execută scenariile de demonstrație:
     * **Scenariul 1 (Concurență):** 3–5 clienți trimit simultan câte 20 de cereri (`round_robin`).
     * **Scenariul 2 (Agregare asincronă):** Cereri cu `broadcast_best` — verificare selectare model optim și paralelism real (latență totală ≈ `max(noduri)`, nu `sum(noduri)`).
     * **Scenariul 3 (Fiabilitate / Failover):** Oprire forțată (`kill`) a Nodului 1 în timpul execuției; verificarea comutării automate și a înregistrării erorilor în `METRICS`.
     * **Scenariul 4 (Backpressure):** Saturarea cozii cu capacitate mică și verificarea răspunsurilor `"OVERLOADED"`.
  2. Colectare metrici de benchmark (throughput cereri/sec, latență medie și p95) pentru raportul lucrării.
  3. Rulare suită completă de teste sub `asan` și `tsan` și verificare `graceful shutdown`.
* **Criteriu de validare (DoD):** Toate cele 4 scenarii rulează reproductibil, zero memory leaks (ASan) și zero data races (TSan).