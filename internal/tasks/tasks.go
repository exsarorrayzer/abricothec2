package tasks

import (
	"encoding/json"
	"fmt"
	"os"
	"path/filepath"
	"regexp"
	"sort"
	"sync"
	"time"
)

const (
	tasksFile   = "tasks.json"
	taskRing    = 1000
	minInterval = 10 * time.Second
	tick        = 1 * time.Second
)

var taskIDRe = regexp.MustCompile(`^[A-Za-z0-9_.\-]{1,64}$`)
var cmdRe = regexp.MustCompile(`^[A-Za-z0-9_]{1,32}$`)

type Task struct {
	ID          string `json:"id"`
	Target      string `json:"target"`
	Cmd         string `json:"cmd"`
	Args        string `json:"args"`
	IntervalSec int    `json:"interval_sec"`
	Enabled     bool   `json:"enabled"`
	LastRun     int64  `json:"last_run"`
	LastStatus  string `json:"last_status"`
	LastMsg     string `json:"last_msg"`
	Runs        int    `json:"runs"`
}

type Runner interface {
	Send(id, cmd, argsB64 string) (status, payload string, err error)
	Online(id string) bool
	Event(msg string)
}

type TaskResult struct {
	Status string 
	Msg    string
}

type Store struct {
	mu     sync.RWMutex
	path   string
	tasks  map[string]*Task
	runner Runner
	stopCh chan struct{}
	wg     sync.WaitGroup
	dirty  bool
	applied map[string]map[string]bool
}

func New(root string, r Runner) *Store {
	return &Store{
		path:    filepath.Join(root, "data", tasksFile),
		tasks:   make(map[string]*Task),
		runner:  r,
		stopCh:  make(chan struct{}),
		applied: make(map[string]map[string]bool),
	}
}

func (s *Store) Start() {
	s.wg.Add(1)
	go s.loop()
}

func (s *Store) Stop() {
	close(s.stopCh)
	s.wg.Wait()
}

func (s *Store) List() []*Task {
	s.mu.RLock()
	defer s.mu.RUnlock()
	out := make([]*Task, 0, len(s.tasks))
	for _, t := range s.tasks {
		cp := *t
		out = append(out, &cp)
	}
	sort.Slice(out, func(i, j int) bool { return out[i].ID < out[j].ID })
	return out
}

func (s *Store) Create(t *Task) (*Task, error) {
	s.mu.Lock()
	if err := s.createUnderLock(t); err != nil {
		s.mu.Unlock()
		return nil, err
	}
	s.mu.Unlock()
	if err := s.saveFile(); err != nil {
		return t, err
	}
	return t, nil
}

func (s *Store) Update(id string, t *Task) (*Task, error) {
	s.mu.Lock()
	if _, ok := s.tasks[id]; !ok {
		s.mu.Unlock()
		return nil, fmt.Errorf("görev bulunamadı: %s", id)
	}
	t.ID = id
	if err := s.createUnderLock(t); err != nil {
		s.mu.Unlock()
		return nil, err
	}
	s.mu.Unlock()
	if err := s.saveFile(); err != nil {
		return t, err
	}
	return t, nil
}

func (s *Store) Delete(id string) error {
	s.mu.Lock()
	if _, ok := s.tasks[id]; !ok {
		s.mu.Unlock()
		return fmt.Errorf("görev bulunamadı: %s", id)
	}
	delete(s.tasks, id)
	s.dirty = true
	s.mu.Unlock()
	return s.saveFile()
}

func (s *Store) Run(id string) error {
	s.mu.RLock()
	t, ok := s.tasks[id]
	s.mu.RUnlock()
	if !ok {
		return fmt.Errorf("görev bulunamadı: %s", id)
	}
	s.runOnce(t)
	return nil
}

func (s *Store) TasksForNewClient(clientID string) []*Task {
	s.mu.RLock()
	defer s.mu.RUnlock()
	out := make([]*Task, 0, len(s.tasks))
	for _, t := range s.tasks {
		if !t.Enabled {
			continue
		}
		if t.Target != "" && t.Target != clientID {
			continue
		}
		if applied, ok := s.applied[clientID]; ok && applied[t.ID] {
			continue
		}
		out = append(out, t)
	}
	return out
}

func (s *Store) MarkTaskApplied(clientID, taskID string) {
	s.mu.Lock()
	defer s.mu.Unlock()
	if s.applied[clientID] == nil {
		s.applied[clientID] = make(map[string]bool)
	}
	s.applied[clientID][taskID] = true
}

func (s *Store) ApplyNewClient(clientID string) {
	ts := s.TasksForNewClient(clientID)
	for _, t := range ts {
		argsB64 := encodeArgs(t.Args)
		status, _, err := s.runner.Send(clientID, t.Cmd, argsB64)
		if err != nil || status != "OK" {
			continue
		}
		s.MarkTaskApplied(clientID, t.ID)
		s.runner.Event(fmt.Sprintf("otogörev: %s — %s (yeni bağlantı)", t.Cmd, clientID))
		_ = s.saveFile()
	}
}

func (s *Store) loop() {
	defer s.wg.Done()
	t := time.NewTicker(tick)
	defer t.Stop()
	for {
		select {
		case <-s.stopCh:
			return
		case <-t.C:
			s.tick()
		}
	}
}

func (s *Store) tick() {
	s.mu.RLock()
	now := time.Now().Unix()
	var due []*Task
	var offline []string
	for _, t := range s.tasks {
		if !t.Enabled {
			continue
		}
		if t.IntervalSec < 10 {
			continue
		}
		if t.LastRun == 0 || now-t.LastRun >= int64(t.IntervalSec) {
			if !s.runner.Online(t.Target) {
				offline = append(offline, t.ID)
				continue
			}
			due = append(due, t)
		}
	}
	s.mu.RUnlock()

	for _, id := range offline {
		s.setResult(id, "çevrimdışı", "hedef çevrimdışı")
	}
	for _, t := range due {
		s.runOnce(t)
	}
}

func (s *Store) runOnce(t *Task) {
	var argsB64 string
	argsB64 = encodeArgs(t.Args)
	status, payload, err := s.runner.Send(t.Target, t.Cmd, argsB64)
	result := "ok"
	msg := ""
	if err != nil {
		result = "hata: " + err.Error()
		msg = err.Error()
	} else if status != "OK" {
		result = "hata: " + status
		if payload != "" {
			msg = payload
		}
	}
	now := time.Now().Unix()
	s.mu.Lock()
	ct, ok := s.tasks[t.ID]
	if ok {
		ct.LastRun = now
		ct.LastStatus = result
		ct.LastMsg = msg
		ct.Runs++
	}
	s.dirty = true
	s.mu.Unlock()
	if ok {
		s.runner.Event(fmt.Sprintf("otogörev: %s — %s", t.Cmd, t.Target))
		_ = s.saveFile()
	}
}

func (s *Store) setResult(id, status, msg string) {
	now := time.Now().Unix()
	s.mu.Lock()
	if ct, ok := s.tasks[id]; ok {
		ct.LastRun = now
		ct.LastStatus = status
		ct.LastMsg = msg
		s.dirty = true
	}
	s.mu.Unlock()
	_ = s.saveFile()
}

func encodeArgs(s string) string {
	return encodeB64([]byte(s))
}

func encodeB64(b []byte) string {
	const enc = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/"
	var sb []byte
	for i := 0; i < len(b); i += 3 {
		v := uint32(b[i]) << 16
		if i+1 < len(b) {
			v |= uint32(b[i+1]) << 8
		}
		if i+2 < len(b) {
			v |= uint32(b[i+2])
		}
		sb = append(sb, enc[(v>>18)&63], enc[(v>>12)&63])
		if i+1 < len(b) {
			sb = append(sb, enc[(v>>6)&63])
		} else {
			sb = append(sb, '=')
		}
		if i+2 < len(b) {
			sb = append(sb, enc[v&63])
		} else {
			sb = append(sb, '=')
		}
	}
	return string(sb)
}

func (s *Store) load() error {
	data, err := os.ReadFile(s.path)
	if err != nil {
		if os.IsNotExist(err) {
			return nil
		}
		return err
	}
	var list []*Task
	if err := json.Unmarshal(data, &list); err != nil {
		return err
	}
	for _, t := range list {
		if t.ID == "" || !taskIDRe.MatchString(t.ID) {
			continue
		}
		s.tasks[t.ID] = t
	}
	return nil
}

func (s *Store) saveFile() error {
	s.mu.RLock()
	list := make([]*Task, 0, len(s.tasks))
	for _, t := range s.tasks {
		cp := *t
		list = append(list, &cp)
	}
	s.mu.RUnlock()
	sort.Slice(list, func(i, j int) bool { return list[i].ID < list[j].ID })
	b, err := json.MarshalIndent(list, "", "  ")
	if err != nil {
		return fmt.Errorf("tasks encode: %w", err)
	}
	b = append(b, '\n')
	dir := filepath.Dir(s.path)
	if err := os.MkdirAll(dir, 0o755); err != nil {
		return fmt.Errorf("tasks klasörü: %w", err)
	}
	tmp := s.path + ".tmp"
	if err := os.WriteFile(tmp, b, 0o644); err != nil {
		return fmt.Errorf("tasks yazılamadı: %w", err)
	}
	if err := os.Rename(tmp, s.path); err != nil {
		_ = os.Remove(tmp)
		return fmt.Errorf("tasks yeniden adlandırılamadı: %w", err)
	}
	s.dirty = false
	return nil
}

func (s *Store) createUnderLock(t *Task) error {
	if t.ID == "" {
		t.ID = genID()
		for s.tasks[t.ID] != nil {
			t.ID = genID()
		}
	} else if !taskIDRe.MatchString(t.ID) {
		return fmt.Errorf("geçersiz görev id: %s", t.ID)
	}
	if !cmdRe.MatchString(t.Cmd) {
		return fmt.Errorf("geçersiz komut: %s", t.Cmd)
	}
	if t.IntervalSec < 10 {
		t.IntervalSec = 10
	}
	if t.Args == "" {
		t.Args = ""
	}
	s.tasks[t.ID] = t
	s.dirty = true
	return nil
}

func genID() string {
	b := make([]byte, 8)
	for i := range b {
		b[i] = 'a' + byte(i)%26 
	}
	now := time.Now().UnixNano()
	var id [8]byte
	for i := 0; i < 8; i++ {
		id[i] = byte(now >> uint(i*8))
	}
	var s []byte
	enc := "0123456789abcdef"
	for i := 0; i < 8; i++ {
		s = append(s, enc[id[i]&15], enc[id[i]>>4])
	}
	return string(s)
}

func (s *Store) Init() error {
	return s.load()
}
