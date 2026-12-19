// The other side of net::grpc's interop tests (tests/net/grpc/grpc_interop.cpp):
// grpc-go's server and client of interop.TestService (testdata/interop.proto),
// with grpc-go's health and reflection services. Built in a scratch module
// that holds google.golang.org/grpc and google.golang.org/protobuf and the
// code protoc-gen-go and protoc-gen-go-grpc write from the proto (never in
// the repository); the test takes the binary from SGCL_GRPC_GO_INTEROP.
//
//	interop server              prints "port N", serves h2c until killed
//	interop client TARGET CASE  runs a case against TARGET ("127.0.0.1:N"), prints "ok" or what failed
package main

import (
	"context"
	"fmt"
	"io"
	"net"
	"os"
	"strings"
	"time"

	"google.golang.org/grpc"
	"google.golang.org/grpc/codes"
	"google.golang.org/grpc/credentials/insecure"
	"google.golang.org/grpc/encoding/gzip"
	"google.golang.org/grpc/health"
	healthpb "google.golang.org/grpc/health/grpc_health_v1"
	"google.golang.org/grpc/metadata"
	"google.golang.org/grpc/reflection"
	reflectionpb "google.golang.org/grpc/reflection/grpc_reflection_v1"
	"google.golang.org/grpc/status"

	pb "sgcl.test/interop/pb"
)

type service struct {
	pb.UnimplementedTestServiceServer
}

func (service) UnaryCall(ctx context.Context, r *pb.SimpleRequest) (*pb.SimpleResponse, error) {
	md, _ := metadata.FromIncomingContext(ctx)
	if v := md.Get("x-test"); len(v) > 0 {
		grpc.SetHeader(ctx, metadata.Pairs("x-test", v[0]))
		grpc.SetTrailer(ctx, metadata.Pairs("x-test-trailer", v[0]))
	}
	if r.SleepMs > 0 {
		select {
		case <-time.After(time.Duration(r.SleepMs) * time.Millisecond):
		case <-ctx.Done():
			return nil, ctx.Err()
		}
	}
	if r.StatusCode != 0 {
		return nil, status.Error(codes.Code(r.StatusCode), r.StatusMessage)
	}
	out := &pb.SimpleResponse{Payload: &pb.Payload{Body: make([]byte, r.ResponseSize)}}
	if v := md.Get("x-test"); len(v) > 0 {
		out.PeerMetadata = v[0]
	}
	return out, nil
}

func (service) StreamingOutputCall(r *pb.StreamingOutputCallRequest, s pb.TestService_StreamingOutputCallServer) error {
	for _, n := range r.ResponseSizes {
		if err := s.Send(&pb.StreamingOutputCallResponse{Payload: &pb.Payload{Body: make([]byte, n)}}); err != nil {
			return err
		}
	}
	return nil
}

func (service) StreamingInputCall(s pb.TestService_StreamingInputCallServer) error {
	total := 0
	for {
		r, err := s.Recv()
		if err == io.EOF {
			return s.SendAndClose(&pb.StreamingInputCallResponse{AggregatedPayloadSize: int32(total)})
		}
		if err != nil {
			return err
		}
		total += len(r.GetPayload().GetBody())
	}
}

func (service) FullDuplexCall(s pb.TestService_FullDuplexCallServer) error {
	for {
		r, err := s.Recv()
		if err == io.EOF {
			return nil
		}
		if err != nil {
			return err
		}
		for _, n := range r.ResponseSizes {
			if err := s.Send(&pb.StreamingOutputCallResponse{Payload: &pb.Payload{Body: make([]byte, n)}}); err != nil {
				return err
			}
		}
	}
}

func serve() {
	l, err := net.Listen("tcp", "127.0.0.1:0")
	if err != nil {
		panic(err)
	}
	s := grpc.NewServer()
	pb.RegisterTestServiceServer(s, service{})
	h := health.NewServer()
	h.SetServingStatus("interop.TestService", healthpb.HealthCheckResponse_SERVING)
	healthpb.RegisterHealthServer(s, h)
	reflection.Register(s)
	fmt.Printf("port %d\n", l.Addr().(*net.TCPAddr).Port)
	os.Stdout.Sync()
	s.Serve(l)
}

func check(cond bool, what string, args ...any) {
	if !cond {
		fmt.Printf("failed: "+what+"\n", args...)
		os.Exit(0)
	}
}

func client(target, which string) {
	conn, err := grpc.NewClient(target, grpc.WithTransportCredentials(insecure.NewCredentials()))
	check(err == nil, "dial: %v", err)
	defer conn.Close()
	c := pb.NewTestServiceClient(conn)
	// a net (RULES, tests under load), not a measure
	ctx, cancel := context.WithTimeout(context.Background(), 30*time.Second)
	defer cancel()
	switch which {
	case "unary":
		r, err := c.UnaryCall(ctx, &pb.SimpleRequest{ResponseSize: 314, Payload: &pb.Payload{Body: make([]byte, 271)}})
		check(err == nil, "unary: %v", err)
		check(len(r.GetPayload().GetBody()) == 314, "unary: size %d", len(r.GetPayload().GetBody()))
	case "large":
		r, err := c.UnaryCall(ctx, &pb.SimpleRequest{ResponseSize: 1 << 20, Payload: &pb.Payload{Body: make([]byte, 1<<20)}})
		check(err == nil, "large: %v", err)
		check(len(r.GetPayload().GetBody()) == 1<<20, "large: size")
	case "gzip":
		r, err := c.UnaryCall(ctx, &pb.SimpleRequest{ResponseSize: 10000, Payload: &pb.Payload{Body: make([]byte, 10000)}}, grpc.UseCompressor(gzip.Name))
		check(err == nil, "gzip: %v", err)
		check(len(r.GetPayload().GetBody()) == 10000, "gzip: size")
	case "server_stream":
		s, err := c.StreamingOutputCall(ctx, &pb.StreamingOutputCallRequest{ResponseSizes: []int32{31415, 9, 2653, 58979}})
		check(err == nil, "server_stream: %v", err)
		var sizes []int
		for {
			m, err := s.Recv()
			if err == io.EOF {
				break
			}
			check(err == nil, "server_stream recv: %v", err)
			sizes = append(sizes, len(m.GetPayload().GetBody()))
		}
		check(fmt.Sprint(sizes) == "[31415 9 2653 58979]", "server_stream: %v", sizes)
	case "client_stream":
		s, err := c.StreamingInputCall(ctx)
		check(err == nil, "client_stream: %v", err)
		for _, n := range []int{27182, 8, 1828, 45904} {
			check(s.Send(&pb.StreamingInputCallRequest{Payload: &pb.Payload{Body: make([]byte, n)}}) == nil, "send")
		}
		r, err := s.CloseAndRecv()
		check(err == nil, "client_stream: %v", err)
		check(r.AggregatedPayloadSize == 74922, "client_stream: %d", r.AggregatedPayloadSize)
	case "bidi":
		s, err := c.FullDuplexCall(ctx)
		check(err == nil, "bidi: %v", err)
		for _, n := range []int32{31415, 9, 2653, 58979} {
			check(s.Send(&pb.StreamingOutputCallRequest{ResponseSizes: []int32{n}}) == nil, "send")
			m, err := s.Recv()
			check(err == nil, "bidi recv: %v", err)
			check(len(m.GetPayload().GetBody()) == int(n), "bidi: size")
		}
		check(s.CloseSend() == nil, "close send")
		_, err = s.Recv()
		check(err == io.EOF, "bidi end: %v", err)
	case "status":
		_, err := c.UnaryCall(ctx, &pb.SimpleRequest{StatusCode: 2, StatusMessage: "test status message \t\n zażółć"})
		st, _ := status.FromError(err)
		check(st.Code() == codes.Unknown && st.Message() == "test status message \t\n zażółć", "status: %v %q", st.Code(), st.Message())
	case "metadata":
		var header, trailer metadata.MD
		ctx = metadata.AppendToOutgoingContext(ctx, "x-test", "value 1")
		r, err := c.UnaryCall(ctx, &pb.SimpleRequest{ResponseSize: 1}, grpc.Header(&header), grpc.Trailer(&trailer))
		check(err == nil, "metadata: %v", err)
		check(r.PeerMetadata == "value 1", "metadata: peer %q", r.PeerMetadata)
		check(len(header.Get("x-test")) == 1 && header.Get("x-test")[0] == "value 1", "metadata: header %v", header)
		check(len(trailer.Get("x-test-trailer")) == 1, "metadata: trailer %v", trailer)
	case "timeout":
		short, cancel2 := context.WithTimeout(context.Background(), 100*time.Millisecond)
		defer cancel2()
		_, err := c.UnaryCall(short, &pb.SimpleRequest{SleepMs: 5000})
		check(status.Code(err) == codes.DeadlineExceeded, "timeout: %v", err)
	case "unimplemented":
		err := conn.Invoke(ctx, "/interop.TestService/Nope", &pb.SimpleRequest{}, &pb.SimpleResponse{})
		check(status.Code(err) == codes.Unimplemented, "unimplemented: %v", err)
	case "health":
		h := healthpb.NewHealthClient(conn)
		r, err := h.Check(ctx, &healthpb.HealthCheckRequest{Service: ""})
		check(err == nil && r.Status == healthpb.HealthCheckResponse_SERVING, "health: %v %v", err, r)
		_, err = h.Check(ctx, &healthpb.HealthCheckRequest{Service: "nope"})
		check(status.Code(err) == codes.NotFound, "health nope: %v", err)
	case "reflection":
		rc := reflectionpb.NewServerReflectionClient(conn)
		s, err := rc.ServerReflectionInfo(ctx)
		check(err == nil, "reflection: %v", err)
		check(s.Send(&reflectionpb.ServerReflectionRequest{MessageRequest: &reflectionpb.ServerReflectionRequest_ListServices{ListServices: "*"}}) == nil, "send")
		m, err := s.Recv()
		check(err == nil, "reflection recv: %v", err)
		var names []string
		for _, sv := range m.GetListServicesResponse().GetService() {
			names = append(names, sv.Name)
		}
		check(strings.Contains(strings.Join(names, ","), "interop.TestService"), "reflection: %v", names)
		check(s.Send(&reflectionpb.ServerReflectionRequest{MessageRequest: &reflectionpb.ServerReflectionRequest_FileContainingSymbol{FileContainingSymbol: "interop.TestService"}}) == nil, "send")
		m, err = s.Recv()
		check(err == nil && len(m.GetFileDescriptorResponse().GetFileDescriptorProto()) >= 1, "reflection symbol: %v %v", err, m)
	default:
		check(false, "no case %s", which)
	}
	fmt.Println("ok")
}

func main() {
	if len(os.Args) >= 2 && os.Args[1] == "server" {
		serve()
		return
	}
	if len(os.Args) >= 4 && os.Args[1] == "client" {
		client(os.Args[2], os.Args[3])
		return
	}
	fmt.Println("interop server | interop client TARGET CASE")
	os.Exit(2)
}
