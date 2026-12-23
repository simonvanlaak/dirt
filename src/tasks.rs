use std::collections::{BTreeMap, VecDeque};

/// Stage 2.3: Deterministic Structured Concurrency Simulator (`Tasks.Deterministic`).
/// Driven by a SplitMix64 seed (`std.Tape` / `bt1_<hex>`) so every concurrent
/// interleaving is 100% reproducible on `dirt test --replay bt1_<hex>`.
#[allow(dead_code)]
#[derive(Debug, Clone, PartialEq, Eq)]
pub enum TaskStatus {
    Ready,
    Done(String),
    Cancelled,
}

#[allow(dead_code)]
#[derive(Debug, Clone)]
pub struct SimTask {
    pub id: u64,
    pub name: String,
    pub steps_remaining: u32,
    pub status: TaskStatus,
}

#[allow(dead_code)]
pub struct DeterministicScheduler {
    pub seed: u64,
    pub state: u64,
    pub next_id: u64,
    pub tasks: BTreeMap<u64, SimTask>,
    pub channels: BTreeMap<String, VecDeque<String>>,
    pub schedule_log: Vec<(u64, String)>,
}

#[allow(dead_code)]
impl DeterministicScheduler {
    pub fn new(seed: u64) -> Self {
        Self {
            seed,
            state: seed,
            next_id: 1,
            tasks: BTreeMap::new(),
            channels: BTreeMap::new(),
            schedule_log: Vec::new(),
        }
    }

    fn next_u64(&mut self) -> u64 {
        self.state = self.state.wrapping_add(0x9e3779b97f4a7c15);
        let mut z = self.state;
        z = (z ^ (z >> 30)).wrapping_mul(0xbf58476d1ce4e5b9);
        z = (z ^ (z >> 27)).wrapping_mul(0x94d049bb133111eb);
        z ^ (z >> 31)
    }

    pub fn spawn(&mut self, name: impl Into<String>, steps: u32) -> u64 {
        let id = self.next_id;
        self.next_id += 1;
        self.tasks.insert(
            id,
            SimTask {
                id,
                name: name.into(),
                steps_remaining: steps.max(1),
                status: TaskStatus::Ready,
            },
        );
        id
    }

    pub fn cancel(&mut self, id: u64) {
        if let Some(t) = self.tasks.get_mut(&id)
            && t.status == TaskStatus::Ready
        {
            t.status = TaskStatus::Cancelled;
            self.schedule_log.push((id, format!("cancel:{}", t.name)));
        }
    }

    pub fn send(&mut self, chan: &str, msg: String) {
        self.channels.entry(chan.to_string()).or_default().push_back(msg);
    }

    pub fn recv(&mut self, chan: &str) -> Option<String> {
        self.channels.get_mut(chan).and_then(|q| q.pop_front())
    }

    /// Run all ready tasks in a deterministic Tape-seeded interleaving until nursery completion.
    pub fn run_nursery(&mut self) -> Vec<(u64, String)> {
        loop {
            let ready: Vec<u64> = self
                .tasks
                .iter()
                .filter(|(_, t)| t.status == TaskStatus::Ready)
                .map(|(id, _)| *id)
                .collect();
            if ready.is_empty() {
                break;
            }
            let pick = (self.next_u64() as usize) % ready.len();
            let tid = ready[pick];
            let t = self.tasks.get_mut(&tid).unwrap();
            t.steps_remaining = t.steps_remaining.saturating_sub(1);
            self.schedule_log.push((tid, format!("step:{}", t.name)));
            if t.steps_remaining == 0 {
                t.status = TaskStatus::Done(t.name.clone());
                self.schedule_log.push((tid, format!("done:{}", t.name)));
            }
        }
        self.schedule_log.clone()
    }
}
