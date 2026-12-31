package tasks

import (
	"abricothe/internal/c2"
)

type C2Runner struct {
	S *c2.Server
}

func NewC2Runner(s *c2.Server) *C2Runner { return &C2Runner{S: s} }

func (r *C2Runner) Send(id, cmd, argsB64 string) (string, string, error) {
	res, err := r.S.SendCommand(id, cmd, argsB64, c2.CommandTimeout(cmd))
	if err != nil {
		return "", "", err
	}
	return res.Status, res.Payload, nil
}

func (r *C2Runner) Online(id string) bool {
	info, ok := r.S.Info(id)
	return ok && info.Online
}

func (r *C2Runner) IP(id string) string {
	info, ok := r.S.Info(id)
	if !ok {
		return ""
	}
	return info.IP
}

func (r *C2Runner) Event(msg string) { r.S.AddEvent(msg) }

var _ Runner = (*C2Runner)(nil)
