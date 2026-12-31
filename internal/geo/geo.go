package geo

import (
	"context"
	"encoding/json"
	"io"
	"net"
	"net/http"
	"sync"
	"time"
)

const (
	lookupTimeout = 800 * time.Millisecond
	publicIPTimeout = 3 * time.Second
	minInterval = 1400 * time.Millisecond
	negativeFail = 10 * time.Minute
	queueCap = 512
)

type Result struct {
	Country     string 
	CountryName string 
}

type entry struct {
	res Result
	ok  bool
	at  time.Time
}

type job struct {
	ip string
	cb func(Result)
}

type Resolver struct {
	mu     sync.Mutex
	cache  map[string]entry
	queue  chan job
	client *http.Client
	last   time.Time
	wg     sync.WaitGroup
	ctx    context.Context
	cancel context.CancelFunc
}

func New() *Resolver {
	ctx, cancel := context.WithCancel(context.Background())
	r := &Resolver{
		cache:  make(map[string]entry),
		queue:  make(chan job, queueCap),
		client: &http.Client{Timeout: lookupTimeout},
		ctx:    ctx,
		cancel: cancel,
	}
	r.wg.Add(1)
	go r.worker()
	return r
}

func (r *Resolver) Close() {
	r.cancel()
	r.wg.Wait()
}

func (r *Resolver) LookupAsync(ip string, cb func(Result)) {
	if !isPublic(ip) {
		return
	}
	select {
	case r.queue <- job{ip: ip, cb: cb}:
	case <-r.ctx.Done():
	default:
	}
}

func (r *Resolver) LookupSync(ip string) Result {
	done := make(chan Result, 1)
	r.LookupAsync(ip, func(res Result) { done <- res })
	select {
	case res := <-done:
		return res
	case <-time.After(lookupTimeout + minInterval + time.Second):
		return Result{}
	case <-r.ctx.Done():
		return Result{}
	}
}

func (r *Resolver) worker() {
	defer r.wg.Done()
	for {
		select {
		case <-r.ctx.Done():
			return
		case j := <-r.queue:
			r.serve(j)
		}
	}
}

func (r *Resolver) serve(j job) {
	res, ok := r.cached(j.ip)
	if !ok {
		res = r.fetch(j.ip)
		r.store(j.ip, res, res != Result{})
		r.mu.Lock()
		wait := minInterval - time.Since(r.last)
		r.last = time.Now()
		r.mu.Unlock()
		if wait > 0 {
			select {
			case <-time.After(wait):
			case <-r.ctx.Done():
				return
			}
		}
	}
	if j.cb != nil {
		j.cb(res)
	}
}

func (r *Resolver) cached(ip string) (Result, bool) {
	r.mu.Lock()
	defer r.mu.Unlock()
	e, ok := r.cache[ip]
	if !ok {
		return Result{}, false
	}
	ttl := negativeFail
	if e.ok {
		ttl = 24 * time.Hour
	}
	if time.Since(e.at) > ttl {
		delete(r.cache, ip)
		return Result{}, false
	}
	return e.res, e.ok
}

func (r *Resolver) store(ip string, res Result, ok bool) {
	r.mu.Lock()
	defer r.mu.Unlock()
	r.cache[ip] = entry{res: res, ok: ok, at: time.Now()}
}

func (r *Resolver) fetch(ip string) Result {
	url := "http://ip-api.com/json/" + ip + "?fields=status,countryCode,country"
	req, err := http.NewRequest(http.MethodGet, url, nil)
	if err != nil {
		return Result{}
	}
	ctx, cancel := context.WithTimeout(r.ctx, lookupTimeout)
	defer cancel()
	req = req.WithContext(ctx)
	resp, err := r.client.Do(req)
	if err != nil {
		return Result{}
	}
	defer resp.Body.Close()
	body, err := io.ReadAll(io.LimitReader(resp.Body, 8192))
	if err != nil {
		return Result{}
	}
	var out struct {
		Status      string `json:"status"`
		CountryCode string `json:"countryCode"`
		Country     string `json:"country"`
	}
	if err := json.Unmarshal(body, &out); err != nil || out.Status != "success" {
		return Result{}
	}
	return Result{Country: out.CountryCode, CountryName: out.Country}
}

func PublicIP(ctx context.Context) string {
	req, err := http.NewRequest(http.MethodGet, "http://ip-api.com/json/?fields=query", nil)
	if err != nil {
		return ""
	}
	cctx, cancel := context.WithTimeout(ctx, publicIPTimeout)
	defer cancel()
	req = req.WithContext(cctx)
	client := &http.Client{Timeout: publicIPTimeout}
	resp, err := client.Do(req)
	if err != nil {
		return ""
	}
	defer resp.Body.Close()
	body, err := io.ReadAll(io.LimitReader(resp.Body, 4096))
	if err != nil {
		return ""
	}
	var out struct {
		Status string `json:"status"`
		Query  string `json:"query"`
	}
	if err := json.Unmarshal(body, &out); err != nil || out.Status != "success" {
		return ""
	}
	ip := net.ParseIP(out.Query)
	if ip == nil || !ip.IsGlobalUnicast() || ip.IsPrivate() {
		return ""
	}
	return out.Query
}

func isPublic(s string) bool {
	ip := net.ParseIP(s)
	if ip == nil {
		return false
	}
	if ip.IsPrivate() || ip.IsLoopback() || ip.IsLinkLocalUnicast() ||
		ip.IsLinkLocalMulticast() || ip.IsUnspecified() || ip.IsMulticast() {
		return false
	}
	return ip.IsGlobalUnicast()
}
