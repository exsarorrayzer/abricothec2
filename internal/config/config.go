package config

import (
	"encoding/json"
	"fmt"
	"os"
	"path/filepath"
	"sync"
)

type Assembly struct {
	Product        string `json:"product"`
	Description    string `json:"description"`
	Company        string `json:"company"`
	Copyright      string `json:"copyright"`
	FileVersion    string `json:"file_version"`
	ProductVersion string `json:"product_version"`
	Output         string `json:"output"`
}

type Options struct {
	Antikill bool `json:"antikill"`
	Registry bool `json:"registry"`
	Schtasks bool `json:"schtasks"`
}

type Builder struct {
	IP       string   `json:"ip"`
	Port     int      `json:"port"`
	RawURL   string   `json:"raw_url"`
	AppName  string   `json:"app_name"`
	Assembly Assembly `json:"assembly"`
	Options  Options  `json:"options"`
}

type Config struct {
	Bind       string  `json:"bind"`
	PanelPort  int     `json:"panel_port"`
	C2Port     int     `json:"c2_port"`
	ExternalIP string  `json:"external_ip"`
	Builder    Builder `json:"builder"`
}

func Default() Config {
	return Config{
		Bind:      "127.0.0.1",
		PanelPort: 8080,
		C2Port:    7777,
		Builder: Builder{
			IP:      "127.0.0.1",
			Port:    7777,
			RawURL:  "",
			AppName: "SecurityHealthService",
			Assembly: Assembly{
				Product:        "Windows Security Health",
				Description:    "Security Health Service",
				Company:        "Microsoft Corporation",
				Copyright:      "Copyright (c) Microsoft Corporation",
				FileVersion:    "1.0.0.0",
				ProductVersion: "1.0.0.0",
				Output:         "client",
			},
			Options: Options{Antikill: true, Registry: true, Schtasks: true},
		},
	}
}

type Store struct {
	mu   sync.RWMutex
	path string
	cfg  Config
}

func Open(path string) (*Store, error) {
	s := &Store{path: path, cfg: Default()}
	data, err := os.ReadFile(path)
	if err != nil {
		if !os.IsNotExist(err) {
			return nil, fmt.Errorf("config okunamadı: %w", err)
		}
		if werr := s.saveLocked(s.cfg); werr != nil {
			return nil, fmt.Errorf("varsayılan config yazılamadı: %w", werr)
		}
		return s, nil
	}
	var c Config
	if jerr := json.Unmarshal(data, &c); jerr != nil {
		// Bozuk config: varsayılanı üret, kararı log'a yansıt (hata döndürmeyelim).
		s.cfg = Default()
		_ = s.saveLocked(s.cfg)
		return s, fmt.Errorf("config.json bozuk, varsayılan üretildi: %w", jerr)
	}
	s.cfg = normalize(c)
	return s, nil
}

func normalize(c Config) Config {
	d := Default()
	if c.Bind == "" {
		c.Bind = d.Bind
	}
	if c.PanelPort <= 0 || c.PanelPort > 65535 {
		c.PanelPort = d.PanelPort
	}
	if c.C2Port <= 0 || c.C2Port > 65535 {
		c.C2Port = d.C2Port
	}
	if c.Builder.IP == "" {
		c.Builder.IP = d.Builder.IP
	}
	if c.Builder.Port <= 0 || c.Builder.Port > 65535 {
		c.Builder.Port = d.Builder.Port
	}
	if c.Builder.AppName == "" {
		c.Builder.AppName = d.Builder.AppName
	}
	if c.Builder.Assembly.Product == "" {
		c.Builder.Assembly.Product = d.Builder.Assembly.Product
	}
	if c.Builder.Assembly.Description == "" {
		c.Builder.Assembly.Description = d.Builder.Assembly.Description
	}
	if c.Builder.Assembly.Company == "" {
		c.Builder.Assembly.Company = d.Builder.Assembly.Company
	}
	if c.Builder.Assembly.Copyright == "" {
		c.Builder.Assembly.Copyright = d.Builder.Assembly.Copyright
	}
	if c.Builder.Assembly.FileVersion == "" {
		c.Builder.Assembly.FileVersion = d.Builder.Assembly.FileVersion
	}
	if c.Builder.Assembly.ProductVersion == "" {
		c.Builder.Assembly.ProductVersion = d.Builder.Assembly.ProductVersion
	}
	if c.Builder.Assembly.Output == "" {
		c.Builder.Assembly.Output = d.Builder.Assembly.Output
	}
	return c
}

func (s *Store) Get() Config {
	s.mu.RLock()
	defer s.mu.RUnlock()
	return s.cfg
}

func (s *Store) Update(fn func(*Config)) error {
	s.mu.Lock()
	defer s.mu.Unlock()
	fn(&s.cfg)
	s.cfg = normalize(s.cfg)
	return s.saveLocked(s.cfg)
}

func (s *Store) Save() error {
	s.mu.RLock()
	defer s.mu.RUnlock()
	return s.saveLocked(s.cfg)
}

func (s *Store) Path() string { return s.path }

func (s *Store) saveLocked(c Config) error {
	b, err := json.MarshalIndent(c, "", "  ")
	if err != nil {
		return fmt.Errorf("config encode: %w", err)
	}
	b = append(b, '\n')
	dir := filepath.Dir(s.path)
	if err := os.MkdirAll(dir, 0o755); err != nil {
		return fmt.Errorf("klasör oluşturulamadı: %w", err)
	}
	tmp := s.path + ".tmp"
	if err := os.WriteFile(tmp, b, 0o644); err != nil {
		return fmt.Errorf("config yazılamadı: %w", err)
	}
	if err := os.Rename(tmp, s.path); err != nil {
		_ = os.Remove(tmp)
		return fmt.Errorf("config yeniden adlandırılamadı: %w", err)
	}
	return nil
}
